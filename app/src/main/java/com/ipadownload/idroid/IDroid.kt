package com.ipadownload.idroid

import android.content.ClipData
import android.content.ComponentName
import android.content.Context
import android.content.Intent
import android.content.pm.PackageManager
import android.net.Uri
import android.os.Build
import androidx.core.content.FileProvider
import java.io.File

/**
 * Supported iOS-on-Android containers whose exported `InstallActivity` accepts
 * an IPA via ACTION_SEND / EXTRA_STREAM (content URI whose display name ends
 * with ".ipa"). Only decrypted (or never-encrypted) IPAs can run there.
 */
enum class InstallTarget(
    val id: String,
    val displayName: String,
    val packageName: String,
    val installActivity: String,
    val releasesUrl: String,
) {
    IDROID(
        id = "idroid",
        displayName = "iDroid",
        packageName = "dev.idroid.panel",
        installActivity = "dev.idroid.panel.InstallActivity",
        releasesUrl = "https://github.com/tiann/iDroid/releases/latest",
    ),
    IPABOX(
        id = "ipabox",
        displayName = "IpaBox",
        packageName = "dev.ipabox.app",
        installActivity = "dev.ipabox.app.InstallActivity",
        releasesUrl = "https://github.com/wkbin/IpaBox/releases/latest",
    );

    companion object {
        fun fromId(id: String?): InstallTarget? =
            entries.firstOrNull { it.id.equals(id?.trim(), ignoreCase = true) }
    }
}

data class TargetInfo(
    val target: InstallTarget,
    val installed: Boolean,
    val versionName: String? = null,
)

/** Pick the active install target: none -> null, single -> that one, multiple -> preferred or first. */
fun resolveActiveTarget(installed: List<InstallTarget>, preferred: InstallTarget?): InstallTarget? = when {
    installed.isEmpty() -> null
    installed.size == 1 -> installed.first()
    else -> preferred?.takeIf { it in installed } ?: installed.first()
}

fun resolveActiveTargetInfo(infos: List<TargetInfo>, preferred: InstallTarget?): TargetInfo? {
    val active = resolveActiveTarget(infos.filter { it.installed }.map { it.target }, preferred) ?: return null
    return infos.firstOrNull { it.target == active }
}

fun formatInstalledSummary(infos: List<TargetInfo>): String {
    val installed = infos.filter { it.installed }
    if (installed.isEmpty()) {
        return "未检测到 iDroid（dev.idroid.panel）或 IpaBox（dev.ipabox.app）"
    }
    return "已安装 " + installed.joinToString(" · ") { info ->
        listOfNotNull(info.target.displayName, info.versionName?.takeIf { it.isNotBlank() }).joinToString(" ")
    }
}

/**
 * iDroid (github.com/tiann/iDroid) and IpaBox (github.com/wkbin/IpaBox) run iOS
 * on Android. Their exported `InstallActivity` accepts an IPA via ACTION_SEND /
 * EXTRA_STREAM (content URI whose display name ends with ".ipa") and installs it
 * to the iOS Home Screen. Only decrypted (or never-encrypted) IPAs can run there.
 */
object IDroid {
    const val PACKAGE = "dev.idroid.panel"
    const val RELEASES_URL = "https://github.com/tiann/iDroid/releases/latest"

    data class Info(val installed: Boolean, val versionName: String? = null)

    fun info(context: Context, target: InstallTarget): TargetInfo = try {
        val packageInfo = if (Build.VERSION.SDK_INT >= 33) {
            context.packageManager.getPackageInfo(target.packageName, PackageManager.PackageInfoFlags.of(0))
        } else {
            @Suppress("DEPRECATION")
            context.packageManager.getPackageInfo(target.packageName, 0)
        }
        TargetInfo(target, true, packageInfo.versionName)
    } catch (_: PackageManager.NameNotFoundException) {
        TargetInfo(target, false)
    }

    fun info(context: Context): Info {
        val result = info(context, InstallTarget.IDROID)
        return Info(result.installed, result.versionName)
    }

    fun allInfo(context: Context): List<TargetInfo> = InstallTarget.entries.map { info(context, it) }

    fun uriFor(context: Context, file: File): Uri =
        FileProvider.getUriForFile(context, "${context.packageName}.files", file)

    /** Hand the IPA to the target container's installer. Throws when missing. */
    fun install(context: Context, file: File, target: InstallTarget = InstallTarget.IDROID) {
        require(file.isFile) { "安装包不存在：${file.name}" }
        require(file.name.endsWith(".ipa", ignoreCase = true)) { "${target.displayName} 只接受 .ipa 文件" }
        val uri = uriFor(context, file)
        val intent = Intent(Intent.ACTION_SEND).apply {
            component = ComponentName(target.packageName, target.installActivity)
            type = "application/octet-stream"
            putExtra(Intent.EXTRA_STREAM, uri)
            clipData = ClipData.newRawUri(file.name, uri)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION or Intent.FLAG_ACTIVITY_NEW_TASK)
        }
        context.grantUriPermission(target.packageName, uri, Intent.FLAG_GRANT_READ_URI_PERMISSION)
        context.startActivity(intent)
    }

    fun openLauncher(context: Context, target: InstallTarget = InstallTarget.IDROID): Boolean {
        val intent = context.packageManager.getLaunchIntentForPackage(target.packageName) ?: return false
        context.startActivity(intent.addFlags(Intent.FLAG_ACTIVITY_NEW_TASK))
        return true
    }

    fun openReleases(context: Context, target: InstallTarget = InstallTarget.IDROID) {
        context.startActivity(
            Intent(Intent.ACTION_VIEW, Uri.parse(target.releasesUrl)).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        )
    }

    /** Generic share sheet for the IPA (other installers, file managers, cloud drives). */
    fun share(context: Context, file: File) {
        val uri = uriFor(context, file)
        val send = Intent(Intent.ACTION_SEND).apply {
            type = "application/octet-stream"
            putExtra(Intent.EXTRA_STREAM, uri)
            clipData = ClipData.newRawUri(file.name, uri)
            addFlags(Intent.FLAG_GRANT_READ_URI_PERMISSION)
        }
        context.startActivity(
            Intent.createChooser(send, file.name).addFlags(Intent.FLAG_ACTIVITY_NEW_TASK)
        )
    }
}
