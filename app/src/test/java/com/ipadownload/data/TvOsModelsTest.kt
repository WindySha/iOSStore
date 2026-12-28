package com.ipadownload.data

import org.junit.Assert.assertEquals
import org.junit.Assert.assertFalse
import org.junit.Assert.assertNull
import org.junit.Assert.assertTrue
import org.junit.Test

class TvOsModelsTest {
    @Test
    fun deviceMappingsAndChartTypesForAppleTv() {
        assertEquals(Device.AppleTV, Device.fromPlatform("appletv"))
        assertEquals(Device.AppleTV, Device.fromPlatform("tvOS"))
        assertEquals(Device.AppleTV, Device.fromPlatform("apple-tv"))
        assertEquals(Device.iPad, Device.fromPlatform("iPad"))
        assertEquals(Device.iPhone, Device.fromPlatform("iphone"))
        assertEquals(Device.iPhone, Device.fromPlatform(null))

        assertEquals("software,tvSoftware", Device.AppleTV.searchEntity)
        assertEquals("tvSoftware", Device.AppleTV.lookupEntity)
        assertEquals("appletv", Device.AppleTV.enginePlatform)

        val tvCharts = ChartType.forDevice(Device.AppleTV)
        assertEquals(3, tvCharts.size)
        assertEquals(
            listOf(
                "topfreeappletvapplications",
                "toppaidappletvapplications",
                "topgrossingappletvapplications",
            ),
            tvCharts.map { it.feed },
        )
    }

    @Test
    fun appleTvGenresExcludeEmptyCatalogsAndStickers() {
        val tvGenreIds = Genres.topFor(Device.AppleTV).map { it.id }.toSet()
        assertFalse(6022 in tvGenreIds)
        assertFalse(6025 in tvGenreIds)
        assertTrue(6014 in tvGenreIds)
        assertFalse(Genres.supports(Device.AppleTV, Genres.byId(6022)))
        assertFalse(Genres.supports(Device.AppleTV, Genres.byId(6025)))
        assertTrue(Genres.supports(Device.iPhone, Genres.byId(6025)))
    }

    @Test
    fun platformFromLinkDetectsAppleTvQueryParam() {
        assertEquals("appletv", AppStoreApi.platformFromLink("https://apps.apple.com/us/app/infuse/id1136220934?platform=appleTV"))
        assertEquals("appletv", AppStoreApi.platformFromLink("https://apps.apple.com/us/app/test/id123?foo=1&platform=appletv&bar=2"))
        assertNull(AppStoreApi.platformFromLink("https://apps.apple.com/us/app/test/id123?platform=iphone"))
        assertNull(AppStoreApi.platformFromLink("https://apps.apple.com/us/app/test/id123"))
    }

    @Test
    fun storeAppPlatformDetectionDistinguishesTvOnlyAndUniversal() {
        val tvOnly = StoreApp(
            trackId = 1046917214,
            supportedDevices = listOf("AppleTV4-AppleTV4"),
            appletvScreenshotUrls = listOf("https://example.com/tv.jpg"),
        )
        assertTrue(tvOnly.supportsAppleTv)
        assertFalse(tvOnly.supportsIos)
        assertTrue(tvOnly.isTvOnly)

        val universal = StoreApp(
            trackId = 1136220934,
            supportedDevices = listOf("iPhone5s-iPhone5s", "AppleTV4-AppleTV4"),
            screenshotUrls = listOf("https://example.com/ios.jpg"),
            appletvScreenshotUrls = listOf("https://example.com/tv.jpg"),
        )
        assertTrue(universal.supportsAppleTv)
        assertTrue(universal.supportsIos)
        assertFalse(universal.isTvOnly)

        val iosOnly = StoreApp(
            trackId = 414478124,
            supportedDevices = listOf("iPhone5s-iPhone5s"),
            screenshotUrls = listOf("https://example.com/ios.jpg"),
        )
        assertFalse(iosOnly.supportsAppleTv)
        assertTrue(iosOnly.supportsIos)
        assertFalse(iosOnly.isTvOnly)
    }
}
