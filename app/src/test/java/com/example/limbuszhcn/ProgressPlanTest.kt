package com.example.limbuszhcn

import org.junit.Assert.assertEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class ProgressPlanTest {
    private fun ProgressPhase.range(kind: TaskKind = TaskKind.Other, step: Int = 0) =
        TaskProgress(title, phase = this, launchStep = step).band(kind)

    @Test fun indexAndMatchingMoveInsideTheSameLaunchStep() {
        for (kind in listOf(TaskKind.Launch, TaskKind.Restart)) {
            val plan = ProgressPlan()
            val scan = ProgressPhase.Fingerprint.range(kind, 3)
            val half = plan.target(scan, .5f, .25f)
            assertEquals(.445f, half, .001f)
            val almost = plan.target(scan, .9f, half)
            assertTrue(almost > half)
            val match = plan.target(ProgressPhase.Match.range(kind, 3), .5f, almost)
            assertTrue(match > almost && match < .85f)
            assertEquals(.99f, plan.target(ProgressPhase.LaunchStep.range(kind, 4), null, match), .001f)
        }
    }

    @Test fun downloadAndExtractShareOnePercentage() {
        for (kind in listOf(TaskKind.Full, TaskKind.Incremental)) {
            val plan = ProgressPlan()
            val band = ProgressPhase.Download.range(kind)
            val quarter = plan.target(band, .25f, 0f)
            assertEquals(.20f, quarter, .001f)
            val downloaded = plan.target(band, 1f, quarter)
            assertEquals(.65f, downloaded, .001f)
            val extracting = plan.target(ProgressPhase.Extract.range(kind), .3f, downloaded)
            assertTrue(extracting > downloaded && extracting < .8f)
        }
    }

    @Test fun lateDownloadRetryAndApkFallbackCanStillAdvance() {
        for ((phase, start) in listOf(ProgressPhase.Download to .66f, ProgressPhase.ApkFallback to .955f)) {
            val plan = ProgressPlan()
            val band = phase.range(TaskKind.Full)
            assertEquals(start, plan.target(band, 0f, start), .001f)
            val half = plan.target(band, .5f, start)
            assertTrue(half > start)
            assertTrue(plan.target(band, 1f, half) > half)
        }
    }

    @Test fun unknownSizeBecomingKnownAndRepeatedDownloadsNeverRewind() {
        val plan = ProgressPlan()
        val band = ProgressPhase.Download.range(TaskKind.Full)
        plan.target(band, null, .05f)
        assertEquals(.36f, plan.target(band, 0f, .36f), .001f)
        val half = plan.target(band, .5f, .36f)
        assertTrue(half > .36f)
        assertEquals(half, plan.target(band, 0f, half), .001f)
        assertTrue(plan.target(band, .1f, half) > half)
    }

    @Test fun importMergeCountsDoNotResetByteProgress() {
        val plan = ProgressPlan()
        val copied = plan.target(ProgressPhase.Import.range(), 1f, 0f)
        val merging = plan.target(ProgressPhase.MergeResources.range(), .1f, copied)
        assertTrue(merging > copied && merging < .99f)
    }

    @Test fun everyRunningStageIsBoundedEvenAfterLaterPhases() {
        for (kind in TaskKind.values()) for (phase in ProgressPhase.values()) for (step in 0..4) {
            val band = phase.range(kind, step)
            for (shown in listOf(0f, .32f, .89f, .99f)) {
                val plan = ProgressPlan()
                for (f in listOf(null, 0f, .5f, 1f)) {
                    val next = plan.target(band, f, shown)
                    assertTrue(next in shown..0.99f)
                }
            }
        }
    }
}
