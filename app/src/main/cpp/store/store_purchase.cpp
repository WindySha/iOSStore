#include "store/store_purchase.h"

#include "core/fmt.h"

#include "core/config.h"
#include "core/crypto.h"
#include "core/error.h"
#include "core/strings.h"
#include "core/url.h"
#include "store/adi_protocol.h"
#include "store/serde.h"

namespace ipa::store {

namespace {

constexpr std::string_view kPurchasePath = "/WebObjects/MZFinance.woa/wa/buyProduct";

bool all_digits_nonempty(std::string_view text) { return str::all_digits(text); }

struct PurchaseResponse {
    std::string failure_type;
    std::string customer_message;
    std::string jingle_doc_type;
    std::string action_kind;
    std::string action_url;
    int64_t status = 0;
};

PurchaseResponse decode_purchase_response(const Plist& value) {
    serde::map(value);
    PurchaseResponse result;
    result.failure_type = serde::string_field(value, "failureType");
    result.customer_message = serde::string_field(value, "customerMessage");
    result.jingle_doc_type = serde::string_field(value, "jingleDocType");
    result.status = serde::i64_field(value, "status");
    if (const Plist* action = value.get("action"); action && action->as_dictionary()) {
        result.action_kind = serde::string_field(*action, "kind");
        result.action_url = serde::string_field(*action, "url");
    }
    return result;
}

constexpr const char* kTemporarilyUnavailable = "item is temporarily unavailable";

constexpr std::string_view kTermsInfoHost = "amp-account.itunes.apple.com";
constexpr std::string_view kTermsInfoPath = "/account/terms/info";
constexpr std::string_view kTermsCheckPath = "/WebObjects/MZFinance.woa/wa/termsCheckSrv";
constexpr std::string_view kTermsCheckPathShort = "/account/terms";
constexpr std::string_view kTermsPagePath =
    "/WebObjects/MZFinance.woa/wa/com.apple.jingle.app.finance.DirectAction/termsPage";
constexpr const char* kTermsType = "MZStore.NewTermsAndConditionsStatement";

bool is_buy_host(std::string_view host) {
    if (host == "buy.itunes.apple.com") return true;
    constexpr std::string_view suffix = "-buy.itunes.apple.com";
    if (!host.ends_with(suffix)) return false;
    std::string_view pod = host.substr(0, host.size() - suffix.size());
    return pod.size() >= 2 && pod[0] == 'p' && all_digits_nonempty(pod.substr(1));
}

bool valid_https_url(const Url& url) {
    return url.scheme() == "https" && url.username().empty() && !url.password() && !url.fragment() &&
           (!url.port() || *url.port() == 443);
}

bool is_terms_page_url(const std::string& raw) {
    std::optional<Url> parsed = Url::try_parse(raw);
    return parsed && valid_https_url(*parsed) && is_buy_host(parsed->host()) && parsed->path() == kTermsPagePath;
}

http::Headers terms_headers(const Account& account) {
    http::Headers headers;
    headers.set("Accept", "application/json");
    headers.set("Content-Type", "application/json");
    headers.set("User-Agent", kDefaultUserAgent);
    for (const auto& [name, value] :
         {std::pair<const char*, const std::string*>{"iCloud-DSID", &account.directory_services_id},
          {"X-Dsid", &account.directory_services_id},
          {"X-Apple-Store-Front", &account.store_front},
          {"X-Token", &account.password_token}}) {
        if (!valid_header_value(*value)) {
            Error error("failed to parse header value");
            throw error.context("invalid saved account header");
        }
        headers.set(name, *value);
    }
    return headers;
}

Json decode_terms_response(const Response& response) {
    if (response.status == 401) throw_password_token_expired();
    if (response.status != 200) {
        bail(ipa::fmt("unexpected terms response status: {}", response.status));
    }
    Json value = response.json();
    if (!value.is_object()) bail("unexpected terms response");
    if (const Json* error_key = value.get("errorMessageKey");
        error_key && error_key->is_string() && *error_key->as_string() == "MZFinance.TermsCheckLoginRequired") {
        throw_password_token_expired();
    }
    const Json* status = value.get("status");
    if (!status || !status->is_integer()) bail("apple returned a terms response without a status");
    if (status->i64() != 0) bail(ipa::fmt("apple terms request failed with status {}", status->i64()));
    return value;
}

void accept_purchase_terms(const PurchaseBackend& backend, const Account& account, const std::string& guid) {
    std::optional<uint64_t> dsid = parse_rust_u64(account.directory_services_id);
    if (!dsid || *dsid == 0) bail("account identifier is required for terms acceptance");
    std::optional<std::string> country = country_code_from_storefront(account.store_front);
    if (!country) bail("invalid account storefront");

    BackendRequest bag_request;
    bag_request.method = "GET";
    bag_request.url = ipa::fmt("https://init.itunes.apple.com/bag.xml?ix=6&guid={}", guid);
    bag_request.headers.set("Accept", "application/xml");
    bag_request.headers.set("User-Agent", kDefaultUserAgent);
    bag_request.no_redirects = true;
    bag_request.response_format = "plist";
    bag_request.timeout = kDefaultAuthenticationTimeout;
    Response bag_response = backend.send_terms(bag_request);
    if (bag_response.status != 200) {
        bail(ipa::fmt("received unexpected status code: {}", bag_response.status));
    }
    Plist bag_root = bag_response.plist(false);
    if (!bag_root.as_dictionary()) bail("Store URL bag is not a dictionary");
    const Plist* bag = bag_root.get("urlBag");
    if (bag && !bag->as_dictionary()) bag = nullptr;
    const Plist* root = &bag_root;
    auto bag_string = [&](const char* key) -> std::string {
        for (const Plist* source : {bag, bag ? nullptr : root}) {
            if (!source) continue;
            const Plist* field = source->get(key);
            if (field && field->as_string()) return *field->as_string();
        }
        return {};
    };
    std::string info_endpoint = bag_string("getTermsByCountryAndTypeSrv");
    std::string check_endpoint = bag_string("terms-check");
    if (info_endpoint.empty()) bail("unsupported terms information endpoint in bag");
    if (check_endpoint.empty()) bail("unsupported terms acceptance endpoint in bag");

    Url info_url = with_context("invalid terms information URL in bag", [&] { return Url::parse(info_endpoint); });
    if (!valid_https_url(info_url) || !str::iequals(info_url.host(), kTermsInfoHost) ||
        info_url.path() != kTermsInfoPath) {
        bail("unsupported terms information endpoint in bag");
    }
    std::vector<std::pair<std::string, std::string>> query = info_url.query_pairs();
    bool has_country = false;
    bool has_terms_type = false;
    for (auto& pair : query) {
        if (pair.first == "cc") {
            pair.second = *country;
            has_country = true;
        } else if (pair.first == "termsType") {
            pair.second = kTermsType;
            has_terms_type = true;
        }
    }
    if (!has_country) query.emplace_back("cc", *country);
    if (!has_terms_type) query.emplace_back("termsType", kTermsType);
    info_url.set_query_pairs(query);

    BackendRequest info_request;
    info_request.method = "GET";
    info_request.url = info_url.str();
    info_request.headers = terms_headers(account);
    info_request.response_format = "json";
    Json info = decode_terms_response(backend.send_terms(info_request));
    const Json* version = info.get("latestTermsVersionId");
    if (!version || version->is_null()) version = info.get("termsVersionId");
    std::optional<uint64_t> version_number = version && version->is_integer() ? version->as_u64() : std::nullopt;
    if (!version_number || *version_number == 0) bail("apple returned an invalid terms version");

    Url check_url = with_context("invalid terms acceptance URL in bag", [&] { return Url::parse(check_endpoint); });
    if (!valid_https_url(check_url) || !is_buy_host(check_url.host()) ||
        (check_url.path() != kTermsCheckPath && check_url.path() != kTermsCheckPathShort)) {
        bail("unsupported terms acceptance endpoint in bag");
    }
    if (str::iequals(check_url.host(), "buy.itunes.apple.com") && !account.pod.empty()) {
        if (!all_digits_nonempty(account.pod)) bail("invalid account pod for terms acceptance");
        std::string query_string = check_url.query() ? "?" + *check_url.query() : std::string();
        check_url = Url::parse(
            ipa::fmt("https://p{}-buy.itunes.apple.com{}{}", account.pod, check_url.path(), query_string));
    }

    Json payload = Json::object({{"accepted", Json(*version_number)}, {"id", Json(account.directory_services_id)}});
    BackendRequest accept_request;
    accept_request.method = "POST";
    accept_request.url = check_url.str();
    accept_request.headers = terms_headers(account);
    accept_request.parameters = &payload;
    accept_request.response_format = "json";
    Json accepted = decode_terms_response(backend.send_terms(accept_request));
    const Json* is_current = accepted.get("isCurrent");
    if (!is_current || !is_current->boolean(false)) bail("apple did not confirm acceptance of the current terms");
}

void purchase_with_pricing(const PurchaseBackend& backend, const Account& account, const App& app,
                           const char* pricing) {
    std::string pod;
    if (!account.pod.empty()) {
        if (!all_digits_nonempty(account.pod)) bail("invalid Store pod identifier");
        pod = ipa::fmt("p{}-", account.pod);
    }
    std::string url = ipa::fmt("https://{}buy.itunes.apple.com{}", pod, kPurchasePath);
    http::Headers headers;
    headers.set("Content-Type", "application/x-apple-plist");
    for (const auto& [name, value] : {std::pair<const char*, const std::string*>{"iCloud-DSID", &account.directory_services_id},
                                      {"X-Dsid", &account.directory_services_id},
                                      {"X-Apple-Store-Front", &account.store_front},
                                      {"X-Token", &account.password_token}}) {
        if (!valid_header_value(*value)) {
            Error error("failed to parse header value");
            throw error.context("invalid saved account header");
        }
        headers.set(name, *value);
    }
    std::string guid = guid_for(backend.hardware_id());
    Json parameters = Json::object({
        {"appExtVrsId", Json("0")},
        {"hasAskedToFulfillPreorder", Json("true")},
        {"buyWithoutAuthorization", Json("true")},
        {"hasDoneAgeCheck", Json("true")},
        {"guid", Json(guid)},
        {"needDiv", Json("0")},
        {"origPage", Json(ipa::fmt("Software-{}", app.id))},
        {"origPageLocation", Json("Buy")},
        {"price", Json("0")},
        {"pricingParameters", Json(pricing)},
        {"productType", Json("C")},
        {"salableAdamId", Json(app.id)},
    });
    bool terms_accepted = false;
    for (;;) {
        BackendRequest request;
        request.method = "POST";
        request.url = url;
        request.headers = headers;
        request.parameters = &parameters;
        request.response_format = "plist";
        Response response = backend.send_purchase(request);
        PurchaseResponse result = response.plist_as(false, decode_purchase_response);
        if (result.jingle_doc_type == "buyProductFailure" && result.action_kind == "Goto" &&
            is_terms_page_url(result.action_url)) {
            if (terms_accepted) bail("apple still requires terms acceptance after confirming the current terms");
            accept_purchase_terms(backend, account, guid);
            terms_accepted = true;
            continue;
        }
        if (result.failure_type == "2059") {
        Error error(kTemporarilyUnavailable);
        error.set("temporarily_unavailable", "1");
        throw error;
        }
        if (result.customer_message == "Subscription Required") {
            bail(ErrorKind::SubscriptionRequired, "subscription required");
        }
        if (result.failure_type == "2034" || result.failure_type == "2042" || result.failure_type == "1008" ||
            result.customer_message == "Your password has changed.") {
            throw_password_token_expired();
        }
        if (result.failure_type == "5002") bail(ErrorKind::LicenseAlreadyExists, "license already exists");
        if (!result.failure_type.empty()) {
            const std::string& reason = result.customer_message.empty() ? result.failure_type : result.customer_message;
            Error error(ErrorKind::StorePurchaseError, ipa::fmt("Apple purchase failed: {}", reason));
            error.set("failure_type", result.failure_type);
            error.set("customer_message", result.customer_message);
            throw error;
        }
        if (response.status == 500) bail(ErrorKind::LicenseAlreadyExists, "license already exists");
        if (result.jingle_doc_type != "purchaseSuccess" || result.status != 0) bail("failed to purchase app");
        return;
    }
}

bool is_temporarily_unavailable(const Error& error) { return !error.field("temporarily_unavailable").empty(); }

}  // namespace

HardwareId store_hardware_id() {
    return with_context("read Store hardware identity", [] { return hardware_mac_address(); });
}

void throw_password_token_expired() { bail(ErrorKind::PasswordTokenExpired, "password token is expired"); }

std::string random_correlation_key() {
    uint8_t bytes[16];
    with_context("generate purchase correlation key", [&] { crypto::random_bytes(bytes, sizeof(bytes)); });
    bytes[6] = uint8_t((bytes[6] & 0x0f) | 0x40);
    bytes[8] = uint8_t((bytes[8] & 0x3f) | 0x80);
    std::string hex = hex_upper(BytesView(bytes, 16));
    return ipa::fmt("{}-{}-{}-{}-{}", hex.substr(0, 8), hex.substr(8, 4), hex.substr(12, 4), hex.substr(16, 4),
                       hex.substr(20));
}

NativePurchaseBackend NativePurchaseBackend::open_in(const std::string& state_directory) {
    NativePurchaseBackend backend;
    backend.hardware_id_ = store_hardware_id();
    std::shared_ptr<Transport> transport = Transport::with_cookies(state_directory);
    backend.sender_ = [transport](const Request& request) { return transport->send_store(request); };
    backend.state_directory_ = state_directory;
    return backend;
}

NativePurchaseBackend NativePurchaseBackend::with_sender(HardwareId hardware_id, Sender sender) {
    NativePurchaseBackend backend;
    backend.hardware_id_ = hardware_id;
    backend.sender_ = std::move(sender);
    return backend;
}

Response NativePurchaseBackend::send_purchase(const BackendRequest& request) const {
    if (request.method != "POST" || request.body) bail("invalid native purchase request");
    Url url = with_context("invalid purchase URL", [&] { return Url::parse(request.url); });
    if (url.host().empty()) bail("purchase URL has no host");
    const std::string& host = url.host();
    std::optional<std::string_view> pod;
    constexpr std::string_view kPodSuffix = "-buy.itunes.apple.com";
    if (host.starts_with('p') && host.ends_with(kPodSuffix) && host.size() >= 1 + kPodSuffix.size()) {
        pod = std::string_view(host).substr(1, host.size() - 1 - kPodSuffix.size());
    }
    if (url.scheme() != "https" || url.path() != kPurchasePath || url.query() ||
        !(host == "buy.itunes.apple.com" || (pod && all_digits_nonempty(*pod)))) {
        bail("unsupported native purchase URL");
    }
    if (!request.parameters) bail("native purchase parameters are missing");
    Json parameters = *request.parameters;
    if (!parameters.is_object()) bail("native purchase parameters must be a dictionary");
    parameters.set("hasBeenAuthedForBuy", Json(true));
    parameters.set("clientCorrelationKey", Json(random_correlation_key()));
    Bytes body = with_context("encode native purchase plist", [&] { return encode_store_plist(parameters); });
    http::Headers headers = request.headers;
    headers.set("User-Agent", kPurchaseUserAgent);
    headers.set("Accept-Encoding", "br, gzip, deflate");
    headers.set("Accept-Language", "en");
    headers.set("X-Apple-Client-Application", "me.majd.ipatool");
    headers.set("X-Apple-TZ", "0");
    headers.set("Content-Length", std::to_string(body.size()));
    Request outgoing;
    outgoing.method = "POST";
    outgoing.url = url;
    outgoing.headers = std::move(headers);
    outgoing.body = std::move(body);
    outgoing.no_redirects = request.no_redirects;
    outgoing.timeout = request.timeout;
    return send_store_request_with_amd(state_directory_, hardware_id_, sender_, outgoing);
}

Response NativePurchaseBackend::send_terms(const BackendRequest& request) const {
    Url url = with_context("invalid terms URL", [&] { return Url::parse(request.url); });
    if (url.scheme() != "https" || url.host().empty()) bail("invalid terms URL");
    Request outgoing;
    outgoing.method = request.method;
    outgoing.url = url;
    outgoing.headers = request.headers;
    outgoing.no_redirects = request.no_redirects;
    outgoing.timeout = request.timeout;
    if (request.body) outgoing.body = Bytes(request.body->begin(), request.body->end());
    if (request.parameters) {
        if (request.method != "POST") bail("terms parameters require a POST request");
        if (!request.parameters->is_object()) bail("terms parameters must be a dictionary");
        std::string text = request.parameters->dump();
        outgoing.body = Bytes(text.begin(), text.end());
        outgoing.headers.set("Content-Type", "application/json");
    }
    if (request.method == "POST") {
        if (!outgoing.body) bail("missing terms request body");
        outgoing.headers.set("Content-Length", std::to_string(outgoing.body->size()));
    }
    return send_store_request_with_amd(state_directory_, hardware_id_, sender_, outgoing);
}

void purchase(const PurchaseBackend& backend, const Account& account, const App& app,
              std::optional<Platform> platform) {
    if (app.id <= 0) bail("an app ID is required to purchase a license");
    if (app.price > 0.0) {
        Error error(ErrorKind::PaidAppUnsupported, "purchasing paid apps is not supported");
        error.set("price", ipa::fmt("{}", app.price));
        throw error;
    }
    try {
        purchase_with_pricing(backend, account, app, "STDQ");
        return;
    } catch (Error& error) {
        if (platform != Platform::Macos && is_temporarily_unavailable(error)) {
            // fall through to GAME pricing
        } else {
            error.context("failed to purchase item with param STDQ");
            throw;
        }
    }
    with_context("failed to purchase item with param GAME",
                 [&] { purchase_with_pricing(backend, account, app, "GAME"); });
}

}  // namespace ipa::store
