package bca182.babymonitor.core

/** The limit fields as typed text, with the checks done before anything is sent. */
data class LimitForm(val tempLo: String, val tempHi: String, val rhLo: String, val rhHi: String, val cryThr: String) {
    fun toLimits(): Limits {
        val tl = number(tempLo, "Lowest temperature", -10.0, 60.0)
        val th = number(tempHi, "Highest temperature", -10.0, 60.0)
        val hl = number(rhLo, "Lowest humidity", 0.0, 100.0)
        val hh = number(rhHi, "Highest humidity", 0.0, 100.0)
        require(tl < th) { "The lowest temperature must be below the highest temperature." }
        require(hl < hh) { "The lowest humidity must be below the highest humidity." }
        return Limits(tl, th, hl, hh, number(cryThr, "Cry score", 0.05, 0.99))
    }

    private fun number(text: String, name: String, min: Double, max: Double): Double {
        val v = text.trim().replace(',', '.').toDoubleOrNull()?.takeIf { it.isFinite() }
        return requireNotNull(v) { "$name is not a number." }
            .also { require(it in min..max) { "$name must be from $min to $max." } }
    }

    companion object {
        fun of(l: Limits) = LimitForm(show(l.tempLo), show(l.tempHi), show(l.rhLo), show(l.rhHi), show(l.cryThr))
        private fun show(v: Double?): String = v?.toString()?.removeSuffix(".0").orEmpty()
    }
}
