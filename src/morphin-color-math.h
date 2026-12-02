/*
 * AMD Adrenalin "Custom Color" math, reconstructed from AMD's open-source
 * Display Core (DAL/DC) color module and checked against the behaviour of the
 * Windows driver (RX 9070 XT / DCN 4.x).
 *
 * Pipeline as the display hardware runs it:
 *   1. Color temperature: 3x3 gamut remap in linear light
 *      (DPP degamma -> gamut remap -> blend -> regamma).
 *      Method 4 (driver default, DalColorTemperatureMethod) = CAT02 von Kries
 *      adaptation from D65 to the white point of the requested temperature,
 *      wrapped in sRGB RGB<->XYZ, then normalized so no row sum exceeds 1.
 *   2. Brightness / contrast / saturation / hue: 3x4 output CSC applied to
 *      gamma-encoded RGB after regamma (MPC OCSC).
 *   Every coefficient is quantized to the hardware S2.13 register format
 *   (clamped to +/-3, truncated toward zero at 1/8192).
 */
#pragma once

#include <math.h>
#include <stdbool.h>
#include <stdint.h>

#define AMDC_PI 3.14159265358979323846

/* white_point_temps[] from DAL color_helper.c (MIT, see NOTICE); the Windows
 * driver uses the same table. {temperature K, x * 10000, y * 10000} */
static const uint32_t amdc_white_point_temps[91][3] = {
	{1000, 6499, 3474},  {1100, 6361, 3594},  {1200, 6226, 3703},  {1300, 6095, 3801},
	{1400, 5966, 3887},  {1500, 5841, 3962},  {1600, 5720, 4025},  {1700, 5601, 4076},
	{1800, 5486, 4118},  {1900, 5375, 4150},  {2000, 5267, 4173},  {2100, 5162, 4188},
	{2200, 5062, 4196},  {2300, 4965, 4198},  {2400, 4872, 4194},  {2500, 4782, 4186},
	{2600, 4696, 4173},  {2700, 4614, 4158},  {2800, 4535, 4139},  {2900, 4460, 4118},
	{3000, 4388, 4095},  {3100, 4320, 4070},  {3200, 4254, 4044},  {3300, 4192, 4018},
	{3400, 4132, 3990},  {3500, 4075, 3962},  {3600, 4021, 3934},  {3700, 3969, 3905},
	{3800, 3919, 3877},  {3900, 3872, 3849},  {4000, 3827, 3820},  {4100, 3784, 3793},
	{4200, 3743, 3765},  {4300, 3704, 3738},  {4400, 3666, 3711},  {4500, 3631, 3685},
	{4600, 3596, 3659},  {4700, 3563, 3634},  {4800, 3532, 3609},  {4900, 3502, 3585},
	{5000, 3473, 3561},  {5100, 3446, 3538},  {5200, 3419, 3516},  {5300, 3394, 3494},
	{5400, 3369, 3472},  {5500, 3346, 3451},  {5600, 3323, 3431},  {5700, 3302, 3411},
	{5800, 3281, 3392},  {5900, 3261, 3373},  {6000, 3242, 3355},  {6100, 3223, 3337},
	{6200, 3205, 3319},  {6300, 3188, 3302},  {6400, 3161, 3296},  {6500, 3127, 3290},
	{6600, 3126, 3264},  {6700, 3125, 3238},  {6800, 3110, 3224},  {6900, 3097, 3209},
	{7000, 3083, 3195},  {7100, 3070, 3181},  {7200, 3058, 3168},  {7300, 3045, 3154},
	{7400, 3034, 3142},  {7500, 3022, 3129},  {7600, 3011, 3117},  {7700, 3000, 3105},
	{7800, 2990, 3094},  {7900, 2980, 3082},  {8000, 2970, 3071},  {8100, 2961, 3061},
	{8200, 2952, 3050},  {8300, 2943, 3040},  {8400, 2934, 3030},  {8500, 2926, 3020},
	{8600, 2917, 3011},  {8700, 2910, 3001},  {8800, 2902, 2992},  {8900, 2894, 2983},
	{9000, 2887, 2975},  {9100, 2880, 2966},  {9200, 2873, 2958},  {9300, 2866, 2950},
	{9400, 2860, 2942},  {9500, 2853, 2934},  {9600, 2847, 2927},  {9700, 2841, 2919},
	{9800, 2835, 2912},  {9900, 2829, 2905},  {10000, 2824, 2898},
};

/* Accepts 1000..10000 K in steps of 50, like the driver.
 * Multiples of 100 index the table; X50 values average the two neighbours
 * with an unsigned integer shift. */
static inline bool amdc_white_point_from_temperature(uint32_t t, uint32_t *x, uint32_t *y)
{
	if (t < 1000 || t > 10000 || t % 50 != 0)
		return false;
	if (t % 100 == 0) {
		uint32_t i = (t - 1000) / 100;
		*x = amdc_white_point_temps[i][1];
		*y = amdc_white_point_temps[i][2];
	} else {
		uint32_t i = (t - 1050) / 100;
		*x = (amdc_white_point_temps[i][1] + amdc_white_point_temps[i + 1][1]) >> 1;
		*y = (amdc_white_point_temps[i][2] + amdc_white_point_temps[i + 1][2]) >> 1;
	}
	return true;
}

/* S2.13 register quantization (fixed_point_to_int_frac + clamp to +/-3). */
static inline double amdc_q_s2_13(double v)
{
	if (v < -3.0)
		v = -3.0;
	if (v > 3.0)
		v = 3.0;
	return trunc(v * 8192.0) / 8192.0;
}

static inline void amdc_mul33(double r[9], const double a[9], const double b[9])
{
	double t[9];
	for (int i = 0; i < 3; i++)
		for (int j = 0; j < 3; j++)
			t[i * 3 + j] = a[i * 3 + 0] * b[0 * 3 + j] + a[i * 3 + 1] * b[1 * 3 + j] +
				       a[i * 3 + 2] * b[2 * 3 + j];
	for (int i = 0; i < 9; i++)
		r[i] = t[i];
}

static inline void amdc_mul33v(double r[3], const double m[9], const double v[3])
{
	double t[3];
	for (int i = 0; i < 3; i++)
		t[i] = m[i * 3 + 0] * v[0] + m[i * 3 + 1] * v[1] + m[i * 3 + 2] * v[2];
	r[0] = t[0];
	r[1] = t[1];
	r[2] = t[2];
}

static inline bool amdc_inv33(double r[9], const double m[9])
{
	double det = m[0] * (m[4] * m[8] - m[5] * m[7]) - m[1] * (m[3] * m[8] - m[5] * m[6]) +
		     m[2] * (m[3] * m[7] - m[4] * m[6]);
	if (det == 0.0)
		return false;
	double t[9];
	t[0] = (m[4] * m[8] - m[5] * m[7]) / det;
	t[1] = -(m[1] * m[8] - m[2] * m[7]) / det;
	t[2] = (m[1] * m[5] - m[2] * m[4]) / det;
	t[3] = -(m[3] * m[8] - m[5] * m[6]) / det;
	t[4] = (m[0] * m[8] - m[2] * m[6]) / det;
	t[5] = -(m[0] * m[5] - m[2] * m[3]) / det;
	t[6] = (m[3] * m[7] - m[4] * m[6]) / det;
	t[7] = -(m[0] * m[7] - m[1] * m[6]) / det;
	t[8] = (m[0] * m[4] - m[1] * m[3]) / det;
	for (int i = 0; i < 9; i++)
		r[i] = t[i];
	return true;
}

static inline void amdc_xy_to_XYZ(double out[3], double x, double y)
{
	out[0] = x / y;
	out[1] = 1.0;
	out[2] = (1.0 - x - y) / y;
}

/* RGB->XYZ normalized primary matrix (DAL calculate_XYZ_to_RGB_3x3). */
static inline void amdc_npm(double out[9], const double prim[6], double wx, double wy)
{
	double P[9], Pi[9], W[3], S[3];
	for (int c = 0; c < 3; c++) {
		double v[3];
		amdc_xy_to_XYZ(v, prim[c * 2], prim[c * 2 + 1]);
		P[0 * 3 + c] = v[0];
		P[1 * 3 + c] = v[1];
		P[2 * 3 + c] = v[2];
	}
	amdc_xy_to_XYZ(W, wx, wy);
	amdc_inv33(Pi, P);
	amdc_mul33v(S, Pi, W);
	for (int r = 0; r < 3; r++)
		for (int c = 0; c < 3; c++)
			out[r * 3 + c] = P[r * 3 + c] * S[c];
}

/* Chromatic adaptation matrices exactly as the driver encodes them
 * (forward to 4 decimals, inverse to 6 for CAT02). */
static const double amdc_cat02[9] = {0.7328, 0.4296, -0.1624, -0.7036, 1.6975, 0.0061, 0.0030, 0.0136, 0.9834};
static const double amdc_cat02_inv[9] = {1.096124, -0.278869, 0.182745, 0.454369, 0.473533,
					 0.072098, -0.009628, -0.005698, 1.015326};

/* Linear-light RGB 3x3 for a color temperature (row-major, out = M * rgb). */
static inline void amdc_temperature_matrix(double out[9], uint32_t temperature)
{
	static const double srgb_prim[6] = {0.64, 0.33, 0.30, 0.60, 0.15, 0.06};
	uint32_t wx, wy;

	for (int i = 0; i < 9; i++)
		out[i] = (i % 4 == 0) ? 1.0 : 0.0;
	if (!amdc_white_point_from_temperature(temperature, &wx, &wy))
		return;

	double npm[9], npm_inv[9], wt[3], wd[3], lt[3], ld[3];
	amdc_npm(npm, srgb_prim, 0.3127, 0.3290);
	amdc_inv33(npm_inv, npm);

	amdc_xy_to_XYZ(wt, wx / 10000.0, wy / 10000.0);
	amdc_xy_to_XYZ(wd, 0.3127, 0.3290); /* D65 hardcoded in driver as 3127/3290 */
	amdc_mul33v(lt, amdc_cat02, wt);
	amdc_mul33v(ld, amdc_cat02, wd);

	double diag[9] = {lt[0] / ld[0], 0, 0, 0, lt[1] / ld[1], 0, 0, 0, lt[2] / ld[2]};
	double cat[9], m[9];
	amdc_mul33(cat, diag, amdc_cat02);
	amdc_mul33(cat, amdc_cat02_inv, cat);
	amdc_mul33(m, cat, npm);
	amdc_mul33(m, npm_inv, m);

	/* As the driver does: divide by the largest |row sum| when it exceeds 1. */
	double mx = 0.0;
	for (int r = 0; r < 3; r++) {
		double s = fabs(m[r * 3 + 0] + m[r * 3 + 1] + m[r * 3 + 2]);
		if (s > mx)
			mx = s;
	}
	if (mx > 1.0)
		for (int i = 0; i < 9; i++)
			m[i] /= mx;

	for (int i = 0; i < 9; i++)
		out[i] = amdc_q_s2_13(m[i]);
}

/* DAL get_hw_value_from_sw_value (integer math, truncating division). */
static inline int amdc_sw_to_hw(int sw, int sw_min, int sw_max, int hw_min, int hw_max)
{
	int dsw = sw_max - sw_min, dhw = hw_max - hw_min;
	if (dsw == 0)
		return hw_min;
	if (dsw != dhw)
		return (sw - sw_min) * dhw / dsw + hw_min;
	return sw + (hw_min - sw_min);
}

/* Gamma-space RGB 3x4 CSC (calculate_rgb_matrix_legacy), row-major,
 * out.r = m[0]*r + m[1]*g + m[2]*b + m[3], etc.
 * UI ranges: brightness -100..100, hue -30..30, contrast 0..200, saturation 0..200. */
static inline void amdc_csc_matrix(double out[12], int brightness, int hue, int contrast, int saturation)
{
	static const double k[18] = {0.701000,  0.236568, -0.587000, 0.464432,  -0.114000, -0.701000,
				     -0.299000, -0.292569, 0.413000,  -0.092482, -0.114000, 0.385051,
				     -0.299000, 0.886000,  -0.587000, -0.741914, 0.886000,  -0.144086};
	static const double luma[3] = {0.299, 0.587, 0.114};

	double h = amdc_sw_to_hw(hue, -30, 30, -30, 30) / 180.0 * AMDC_PI;
	double c = amdc_sw_to_hw(contrast, 0, 200, 50, 150) / 100.0;
	double s = amdc_sw_to_hw(saturation, 0, 200, 0, 200) / 100.0;
	double b = amdc_sw_to_hw(brightness, -100, 100, -25, 25) / 100.0;
	double ch = cos(h), sh = sin(h);

	for (int r = 0; r < 3; r++) {
		for (int col = 0; col < 3; col++) {
			const double *kk = &k[(r * 3 + col) * 2];
			out[r * 4 + col] = amdc_q_s2_13(c * (luma[col] + s * (ch * kk[0] + sh * kk[1])));
		}
		out[r * 4 + 3] = amdc_q_s2_13(b);
	}
}
