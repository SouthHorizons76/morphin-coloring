/* Checks the reconstructed AMD math against reference values computed with an
 * independent numpy implementation, plus basic invariants. */
#include <stdio.h>
#include <math.h>
#include "morphin-color-math.h"
#include "morphin-ace.h"

static int fails = 0;

static void expect(const char *what, double got, double want, double tol)
{
	if (fabs(got - want) > tol) {
		printf("FAIL %s: got %.6f want %.6f\n", what, got, want);
		fails++;
	}
}

int main(void)
{
	double c[12], t[9];
	uint32_t x, y;

	/* CSC identity at UI defaults */
	amdc_csc_matrix(c, 0, 0, 100, 100);
	for (int r = 0; r < 3; r++)
		for (int k = 0; k < 4; k++)
			expect("csc identity", c[r * 4 + k], (k == r) ? 1.0 : 0.0, 1e-9);

	/* Saturation 200 */
	amdc_csc_matrix(c, 0, 0, 100, 200);
	expect("sat200 c11", c[0], 1.70093, 1e-5);
	expect("sat200 c12", c[1], -0.58691, 1e-5);
	expect("sat200 c33", c[10], 1.88599, 1e-5);

	/* Brightness +100 -> +0.25 offset, contrast 0 -> 0.5 gain at sat 0 */
	amdc_csc_matrix(c, 100, 30, 0, 0);
	expect("b100 offset", c[3], 0.25, 1e-9);
	expect("c0 s0 luma r", c[0], 0.14941, 1e-5);

	/* White point lookup incl. the driver's X50 averaging */
	amdc_white_point_from_temperature(6500, &x, &y);
	expect("wp6500 x", x, 3127, 0);
	amdc_white_point_from_temperature(6550, &x, &y);
	expect("wp6550 x", x, (3127 + 3126) >> 1, 0);
	expect("wp6550 y", y, (3290 + 3264) >> 1, 0);
	if (amdc_white_point_from_temperature(6525, &x, &y)) {
		printf("FAIL 6525 accepted\n");
		fails++;
	}

	/* Temperature matrices */
	amdc_temperature_matrix(t, 8000);
	expect("8000 m00", t[0], 0.80591, 1e-5);
	expect("8000 m11", t[4], 0.81750, 1e-5);
	expect("8000 m22", t[8], 0.97412, 1e-5);
	amdc_temperature_matrix(t, 4000);
	expect("4000 white b", t[6] + t[7] + t[8], 0.35864, 2e-4);

	/* ACE model: identity at strength 0, monotonic with fixed endpoints,
	 * slope within limits, dark scene gets lifted, ramp converges. */
	{
		struct ace_state s;
		double hist[ACE_BINS];
		for (int i = 0; i < ACE_BINS; i++)
			hist[i] = (i < 16) ? 10.0 : 1.0; /* dark-heavy scene */

		ace_reset(&s);
		ace_update(&s, hist, 0);
		for (int k = 0; k < ACE_POINTS; k++)
			expect("ace s0 identity", s.pts[k], (double)k / ACE_BINS, 1e-9);

		ace_reset(&s);
		for (int f = 0; f < 60; f++)
			ace_update(&s, hist, 10);
		expect("ace p0", s.pts[0], 0.0, 1e-9);
		expect("ace p64", s.pts[ACE_BINS], 1.0, 1e-9);
		double minsl = 1e9, maxsl = 0;
		for (int k = 1; k < ACE_POINTS; k++) {
			double sl = (s.pts[k] - s.pts[k - 1]) * ACE_BINS;
			if (sl < minsl)
				minsl = sl;
			if (sl > maxsl)
				maxsl = sl;
		}
		if (minsl < 0.4 || maxsl > 1.9) {
			printf("FAIL ace slope range %.3f..%.3f\n", minsl, maxsl);
			fails++;
		}
		if (!(s.pts[8] > 8.0 / ACE_BINS)) {
			printf("FAIL ace dark lift %.4f\n", s.pts[8]);
			fails++;
		}
		printf("ace: slope %.3f..%.3f, y(0.125)=%.4f\n", minsl, maxsl, s.pts[8]);
	}

	if (fails) {
		printf("%d math checks failed\n", fails);
		return 1;
	}
	printf("math checks passed\n");
	return 0;
}
