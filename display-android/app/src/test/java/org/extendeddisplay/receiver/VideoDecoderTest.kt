package org.extendeddisplay.receiver

import org.junit.Assert.assertArrayEquals
import org.junit.Assert.assertTrue
import org.junit.Test

class VideoDecoderTest {
    @Test fun mixedStartCodesExcludeDelimiterAndSlice() {
        val frame = byteArrayOf(0, 0, 1, 9, 16, 0, 0, 0, 1, 103, 66, 0, 30,
            0, 0, 1, 104, 42, 0, 0, 0, 1, 101, 46)
        val config = avcConfig(frame)
        assertArrayEquals(byteArrayOf(0, 0, 0, 1, 103, 66, 0, 30), config[0])
        assertArrayEquals(byteArrayOf(0, 0, 0, 1, 104, 42), config[1])
    }

    @Test fun preservesEscapedBytesAndFinalParameterSet() {
        val frame = byteArrayOf(0, 0, 1, 103, 0, 0, 3, 1, 4, 0, 0, 1, 104, 8)
        val config = avcConfig(frame)
        assertArrayEquals(byteArrayOf(0, 0, 0, 1, 103, 0, 0, 3, 1, 4), config[0])
        assertArrayEquals(byteArrayOf(0, 0, 0, 1, 104, 8), config[1])
    }

    @Test fun incompleteConfigurationIsNeverSubmitted() {
        assertTrue(avcConfig(byteArrayOf()).isEmpty())
        assertTrue(avcConfig(byteArrayOf(0, 0, 1, 103, 5, 0, 0, 1)).isEmpty())
        assertTrue(avcConfig(byteArrayOf(0, 0, 1, 104, 42)).isEmpty())
    }
}
