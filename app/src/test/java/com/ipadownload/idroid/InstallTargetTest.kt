package com.ipadownload.idroid

import org.junit.Assert.assertEquals
import org.junit.Assert.assertNull
import org.junit.Test

class InstallTargetTest {
    @Test
    fun fromIdMatchesCaseInsensitivelyAndTrims() {
        assertEquals(InstallTarget.IDROID, InstallTarget.fromId("idroid"))
        assertEquals(InstallTarget.IDROID, InstallTarget.fromId("  IDroid  "))
        assertEquals(InstallTarget.IPABOX, InstallTarget.fromId("ipabox"))
        assertEquals(InstallTarget.IPABOX, InstallTarget.fromId("IpaBox"))
        assertNull(InstallTarget.fromId(null))
        assertNull(InstallTarget.fromId(""))
        assertNull(InstallTarget.fromId("unknown"))
    }

    @Test
    fun targetMetadataMatchesExpectedPackagesAndActivities() {
        assertEquals("dev.idroid.panel", InstallTarget.IDROID.packageName)
        assertEquals("dev.idroid.panel.InstallActivity", InstallTarget.IDROID.installActivity)
        assertEquals("https://github.com/tiann/iDroid/releases/latest", InstallTarget.IDROID.releasesUrl)

        assertEquals("dev.ipabox.app", InstallTarget.IPABOX.packageName)
        assertEquals("dev.ipabox.app.InstallActivity", InstallTarget.IPABOX.installActivity)
        assertEquals("https://github.com/wkbin/IpaBox/releases/latest", InstallTarget.IPABOX.releasesUrl)
    }

    @Test
    fun resolveActiveTargetHandlesAllInstallCombinations() {
        val prefs = listOf(null, InstallTarget.IDROID, InstallTarget.IPABOX)

        // None installed -> always null
        prefs.forEach { preferred ->
            assertNull(resolveActiveTarget(emptyList(), preferred))
        }

        // Only iDroid installed -> always iDroid regardless of stale preference
        prefs.forEach { preferred ->
            assertEquals(InstallTarget.IDROID, resolveActiveTarget(listOf(InstallTarget.IDROID), preferred))
        }

        // Only IpaBox installed -> always IpaBox regardless of stale preference
        prefs.forEach { preferred ->
            assertEquals(InstallTarget.IPABOX, resolveActiveTarget(listOf(InstallTarget.IPABOX), preferred))
        }

        // Both installed -> preferred if set, otherwise first installed
        val both = listOf(InstallTarget.IDROID, InstallTarget.IPABOX)
        assertEquals(InstallTarget.IDROID, resolveActiveTarget(both, null))
        assertEquals(InstallTarget.IDROID, resolveActiveTarget(both, InstallTarget.IDROID))
        assertEquals(InstallTarget.IPABOX, resolveActiveTarget(both, InstallTarget.IPABOX))
    }

    @Test
    fun resolveActiveTargetInfoReturnsMatchingEntryWithVersion() {
        val infos = listOf(
            TargetInfo(InstallTarget.IDROID, installed = true, versionName = "1.2.0"),
            TargetInfo(InstallTarget.IPABOX, installed = true, versionName = "0.30.0"),
        )
        assertEquals(
            TargetInfo(InstallTarget.IPABOX, installed = true, versionName = "0.30.0"),
            resolveActiveTargetInfo(infos, InstallTarget.IPABOX),
        )
        assertEquals(
            TargetInfo(InstallTarget.IDROID, installed = true, versionName = "1.2.0"),
            resolveActiveTargetInfo(infos, null),
        )

        val onlyIpaBox = listOf(
            TargetInfo(InstallTarget.IDROID, installed = false, versionName = null),
            TargetInfo(InstallTarget.IPABOX, installed = true, versionName = "0.30.0"),
        )
        assertEquals(
            TargetInfo(InstallTarget.IPABOX, installed = true, versionName = "0.30.0"),
            resolveActiveTargetInfo(onlyIpaBox, InstallTarget.IDROID),
        )

        val none = listOf(
            TargetInfo(InstallTarget.IDROID, installed = false),
            TargetInfo(InstallTarget.IPABOX, installed = false),
        )
        assertNull(resolveActiveTargetInfo(none, InstallTarget.IPABOX))
    }

    @Test
    fun formatInstalledSummaryFormatsAllStates() {
        assertEquals(
            "未检测到 iDroid（dev.idroid.panel）或 IpaBox（dev.ipabox.app）",
            formatInstalledSummary(
                listOf(
                    TargetInfo(InstallTarget.IDROID, installed = false),
                    TargetInfo(InstallTarget.IPABOX, installed = false),
                ),
            ),
        )
        assertEquals(
            "已安装 iDroid 1.2.0",
            formatInstalledSummary(
                listOf(
                    TargetInfo(InstallTarget.IDROID, installed = true, versionName = "1.2.0"),
                    TargetInfo(InstallTarget.IPABOX, installed = false),
                ),
            ),
        )
        assertEquals(
            "已安装 iDroid",
            formatInstalledSummary(
                listOf(
                    TargetInfo(InstallTarget.IDROID, installed = true, versionName = null),
                    TargetInfo(InstallTarget.IPABOX, installed = false),
                ),
            ),
        )
        assertEquals(
            "已安装 IpaBox 0.30.0",
            formatInstalledSummary(
                listOf(
                    TargetInfo(InstallTarget.IDROID, installed = false),
                    TargetInfo(InstallTarget.IPABOX, installed = true, versionName = "0.30.0"),
                ),
            ),
        )
        assertEquals(
            "已安装 iDroid 1.2.0 · IpaBox 0.30.0",
            formatInstalledSummary(
                listOf(
                    TargetInfo(InstallTarget.IDROID, installed = true, versionName = "1.2.0"),
                    TargetInfo(InstallTarget.IPABOX, installed = true, versionName = "0.30.0"),
                ),
            ),
        )
    }
}
