/*
 * Dynamic Contrast, modelled on the stages of AMD's ACE (Adaptive Contrast
 * Enhancement). APPROXIMATION: AMD's tuning tables and exact fixed-point steps
 * are not known, so the constants here are my own.
 *
 * Stages:
 *   - 64-bin luma histogram in, 64-segment piecewise-linear curve out (65 points),
 *   - scene-change detection from the histogram difference to the previous frame,
 *   - static-content hold with hysteresis,
 *   - curve from the histogram distribution with a gain that depends on mean luma,
 *   - slope limit via clip-limited redistribution,
 *   - temporal ramp whose step grows with the curve difference, fast path on scene change.
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <string.h>

#define ACE_BINS 64
#define ACE_POINTS (ACE_BINS + 1)

struct ace_state {
	double hist_prev[ACE_BINS];
	double pts[ACE_POINTS];
	bool valid;
	int static_frames;
};

static inline void ace_reset(struct ace_state *s)
{
	memset(s, 0, sizeof(*s));
	for (int i = 0; i < ACE_POINTS; i++)
		s->pts[i] = (double)i / ACE_BINS;
}

/* Strength gain vs scene mean luma: strongest on mid-tone scenes, eased off
 * on very dark or very bright scenes so they are not crushed or blown out. */
static inline double ace_mean_gain(double mean)
{
	double d = fabs(2.0 * mean - 1.0);
	return 0.35 + 0.65 * (1.0 - pow(d, 1.5));
}

/* counts: raw histogram (any scale). strength: 0..10. Returns true if pts changed. */
static inline bool ace_update(struct ace_state *s, const double counts[ACE_BINS], int strength)
{
	double total = 0.0, h[ACE_BINS];
	for (int i = 0; i < ACE_BINS; i++)
		total += counts[i];
	if (total <= 0.0)
		return false;
	for (int i = 0; i < ACE_BINS; i++)
		h[i] = counts[i] / total;

	/* Scene-change / static-content detection. */
	double diff = 0.0;
	for (int i = 0; i < ACE_BINS; i++)
		diff += fabs(h[i] - s->hist_prev[i]);
	memcpy(s->hist_prev, h, sizeof(h));
	bool scene_change = !s->valid || diff > 0.30;
	if (diff < 0.002)
		s->static_frames++;
	else
		s->static_frames = 0;
	if (s->valid && s->static_frames > 30)
		return false;

	double mean = 0.0;
	for (int i = 0; i < ACE_BINS; i++)
		mean += (i + 0.5) / ACE_BINS * h[i];

	/* Clip-limited distribution. With clip ratio c, the final curve slope stays
	 * within [1 - a, 1 + a*(c - 1)]: this is the max-slope limit. */
	const double clip_ratio = 2.5;
	double clip = clip_ratio / ACE_BINS, excess = 0.0, hc[ACE_BINS];
	for (int i = 0; i < ACE_BINS; i++) {
		hc[i] = h[i] > clip ? clip : h[i];
		excess += h[i] - hc[i];
	}
	for (int i = 0; i < ACE_BINS; i++)
		hc[i] += excess / ACE_BINS;

	double a = (strength < 0 ? 0 : strength > 10 ? 10 : strength) / 10.0 * 0.55 * ace_mean_gain(mean);

	double target[ACE_POINTS], cdf = 0.0;
	target[0] = 0.0;
	for (int k = 1; k < ACE_POINTS; k++) {
		cdf += hc[k - 1];
		double x = (double)k / ACE_BINS;
		target[k] = x + a * (cdf - x);
	}
	target[ACE_BINS] = 1.0;

	/* Temporal ramp. */
	double maxd = 0.0;
	for (int k = 0; k < ACE_POINTS; k++) {
		double d = fabs(target[k] - s->pts[k]);
		if (d > maxd)
			maxd = d;
	}
	double step = scene_change ? (s->valid ? 0.5 : 1.0) : fmin(0.25, fmax(0.04, 0.04 + 0.5 * maxd));
	for (int k = 0; k < ACE_POINTS; k++)
		s->pts[k] += step * (target[k] - s->pts[k]);
	for (int k = 1; k < ACE_POINTS; k++)
		if (s->pts[k] < s->pts[k - 1])
			s->pts[k] = s->pts[k - 1];
	s->valid = true;
	return true;
}

/* Resample the 65-point PWL curve to an n-entry LUT. */
static inline void ace_to_lut(const struct ace_state *s, float *lut, int n)
{
	for (int i = 0; i < n; i++) {
		double x = (double)i / (n - 1) * ACE_BINS;
		int k = (int)x;
		if (k >= ACE_BINS)
			k = ACE_BINS - 1;
		double fr = x - k;
		lut[i] = (float)(s->pts[k] + (s->pts[k + 1] - s->pts[k]) * fr);
	}
}
