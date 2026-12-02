/*
 * Morphin Coloring - OBS filter replicating AMD Adrenalin "Custom Color" and
 * "Display Color Enhancement: Dynamic Contrast".
 *
 * Custom Color math: see morphin-color-math.h.
 * Dynamic Contrast: AMD runs this in display firmware from a per-frame luma
 * histogram. This is a histogram-adaptive approximation of the same idea
 * (morphin-ace.h), not a copy of AMD's algorithm.
 */
#include <obs-module.h>
#include <graphics/vec4.h>
#include <graphics/matrix4.h>
#include <util/bmem.h>
#include <string.h>

#include "morphin-color-math.h"
#include "morphin-ace.h"

OBS_DECLARE_MODULE()
OBS_MODULE_USE_DEFAULT_LOCALE("morphin-coloring", "en-US")

#define S_CUSTOM_COLOR "custom_color"
#define S_TEMP_CONTROL "temp_control"
#define S_TEMPERATURE "temperature"
#define S_BRIGHTNESS "brightness"
#define S_HUE "hue"
#define S_CONTRAST "contrast"
#define S_SATURATION "saturation"
#define S_DCE_MODE "dce_mode"
#define S_DCE_STRENGTH "dce_strength"

#define DCE_DISABLED 0
#define DCE_DYNAMIC_CONTRAST 1

#define LUT_SIZE 256
#define HIST_BINS 64
#define ANALYSIS_W 160
#define ANALYSIS_H 90

struct morphin_filter {
	obs_source_t *context;
	gs_effect_t *effect;

	gs_eparam_t *p_temp_r, *p_temp_g, *p_temp_b, *p_use_temp;
	gs_eparam_t *p_csc_r, *p_csc_g, *p_csc_b, *p_use_csc;
	gs_eparam_t *p_lut, *p_use_dc;

	gs_texrender_t *src_render;
	gs_texrender_t *small_render;
	gs_stagesurf_t *stage[2];
	bool stage_ready[2];
	int stage_idx;
	gs_texture_t *lut_tex;

	bool custom_color;
	bool temp_control;
	int temperature;
	int brightness, hue, contrast, saturation;
	int dce_mode;
	int dce_strength;

	struct vec4 temp_rows[3];
	struct vec4 csc_rows[3];

	struct ace_state ace;
	float curve[LUT_SIZE];
	bool curve_valid;
};

static const char *morphin_get_name(void *unused)
{
	UNUSED_PARAMETER(unused);
	return obs_module_text("MorphinColoring");
}

static void rebuild_matrices(struct morphin_filter *f)
{
	double t[9], c[12];
	amdc_temperature_matrix(t, (uint32_t)f->temperature);
	amdc_csc_matrix(c, f->brightness, f->hue, f->contrast, f->saturation);
	for (int r = 0; r < 3; r++) {
		vec4_set(&f->temp_rows[r], (float)t[r * 3 + 0], (float)t[r * 3 + 1], (float)t[r * 3 + 2], 0.0f);
		vec4_set(&f->csc_rows[r], (float)c[r * 4 + 0], (float)c[r * 4 + 1], (float)c[r * 4 + 2],
			 (float)c[r * 4 + 3]);
	}
}

static void morphin_update(void *data, obs_data_t *s)
{
	struct morphin_filter *f = data;
	f->custom_color = obs_data_get_bool(s, S_CUSTOM_COLOR);
	f->temp_control = obs_data_get_bool(s, S_TEMP_CONTROL);
	f->temperature = (int)obs_data_get_int(s, S_TEMPERATURE);
	f->temperature = (f->temperature / 50) * 50;
	f->brightness = (int)obs_data_get_int(s, S_BRIGHTNESS);
	f->hue = (int)obs_data_get_int(s, S_HUE);
	f->contrast = (int)obs_data_get_int(s, S_CONTRAST);
	f->saturation = (int)obs_data_get_int(s, S_SATURATION);
	int mode = (int)obs_data_get_int(s, S_DCE_MODE);
	if (mode != f->dce_mode) {
		f->curve_valid = false;
		ace_reset(&f->ace);
	}
	f->dce_mode = mode;
	int strength = (int)obs_data_get_int(s, S_DCE_STRENGTH);
	if (strength != f->dce_strength)
		f->ace.static_frames = 0; /* release static-content hold */
	f->dce_strength = strength;
	rebuild_matrices(f);
}

static void morphin_destroy(void *data)
{
	struct morphin_filter *f = data;
	obs_enter_graphics();
	gs_effect_destroy(f->effect);
	gs_texrender_destroy(f->src_render);
	gs_texrender_destroy(f->small_render);
	gs_stagesurface_destroy(f->stage[0]);
	gs_stagesurface_destroy(f->stage[1]);
	gs_texture_destroy(f->lut_tex);
	obs_leave_graphics();
	bfree(f);
}

static void *morphin_create(obs_data_t *settings, obs_source_t *context)
{
	struct morphin_filter *f = bzalloc(sizeof(*f));
	f->context = context;
	ace_reset(&f->ace);

	char *path = obs_module_file("morphin_coloring.effect");
	obs_enter_graphics();
	char *err = NULL;
	f->effect = gs_effect_create_from_file(path, &err);
	if (!f->effect) {
		blog(LOG_ERROR, "[morphin-coloring] effect load failed: %s", err ? err : "(no message)");
	} else {
		f->p_temp_r = gs_effect_get_param_by_name(f->effect, "temp_r");
		f->p_temp_g = gs_effect_get_param_by_name(f->effect, "temp_g");
		f->p_temp_b = gs_effect_get_param_by_name(f->effect, "temp_b");
		f->p_use_temp = gs_effect_get_param_by_name(f->effect, "use_temp");
		f->p_csc_r = gs_effect_get_param_by_name(f->effect, "csc_r");
		f->p_csc_g = gs_effect_get_param_by_name(f->effect, "csc_g");
		f->p_csc_b = gs_effect_get_param_by_name(f->effect, "csc_b");
		f->p_use_csc = gs_effect_get_param_by_name(f->effect, "use_csc");
		f->p_lut = gs_effect_get_param_by_name(f->effect, "dc_lut");
		f->p_use_dc = gs_effect_get_param_by_name(f->effect, "use_dc");
	}
	bfree(err);

	f->src_render = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	f->small_render = gs_texrender_create(GS_RGBA, GS_ZS_NONE);
	f->stage[0] = gs_stagesurface_create(ANALYSIS_W, ANALYSIS_H, GS_RGBA);
	f->stage[1] = gs_stagesurface_create(ANALYSIS_W, ANALYSIS_H, GS_RGBA);

	float identity[LUT_SIZE];
	for (int i = 0; i < LUT_SIZE; i++)
		identity[i] = (float)i / (LUT_SIZE - 1);
	const uint8_t *init = (const uint8_t *)identity;
	f->lut_tex = gs_texture_create(LUT_SIZE, 1, GS_R32F, 1, &init, GS_DYNAMIC);
	obs_leave_graphics();
	bfree(path);

	if (!f->effect) {
		morphin_destroy(f);
		return NULL;
	}

	morphin_update(f, settings);
	return f;
}

/* ---- Dynamic Contrast: ACE model, see morphin-ace.h --------------------- */

static void update_curve_from_pixels(struct morphin_filter *f, const uint8_t *px, uint32_t linesize)
{
	double hist[HIST_BINS] = {0};
	double total = 0.0;

	for (uint32_t y = 0; y < ANALYSIS_H; y++) {
		const uint8_t *row = px + (size_t)y * linesize;
		for (uint32_t x = 0; x < ANALYSIS_W; x++) {
			const uint8_t *p = row + x * 4;
			double a = p[3] / 255.0;
			if (a <= 0.0)
				continue;
			double r = p[0] / 255.0 / a, g = p[1] / 255.0 / a, b = p[2] / 255.0 / a;
			double luma = 0.2126 * r + 0.7152 * g + 0.0722 * b;
			int bin = (int)(luma * HIST_BINS);
			if (bin < 0)
				bin = 0;
			if (bin >= HIST_BINS)
				bin = HIST_BINS - 1;
			hist[bin] += a;
			total += a;
		}
	}
	if (total <= 0.0)
		return;

	if (ace_update(&f->ace, hist, f->dce_strength) || !f->curve_valid) {
		ace_to_lut(&f->ace, f->curve, LUT_SIZE);
		f->curve_valid = true;
	}
	gs_texture_set_image(f->lut_tex, (const uint8_t *)f->curve, LUT_SIZE * sizeof(float), false);
}

static void analyze_frame(struct morphin_filter *f, gs_texture_t *src)
{
	gs_effect_t *def = obs_get_base_effect(OBS_EFFECT_DEFAULT);

	gs_texrender_reset(f->small_render);
	if (gs_texrender_begin(f->small_render, ANALYSIS_W, ANALYSIS_H)) {
		gs_ortho(0.0f, (float)ANALYSIS_W, 0.0f, (float)ANALYSIS_H, -100.0f, 100.0f);
		gs_effect_set_texture(gs_effect_get_param_by_name(def, "image"), src);
		while (gs_effect_loop(def, "Draw"))
			gs_draw_sprite(src, 0, ANALYSIS_W, ANALYSIS_H);
		gs_texrender_end(f->small_render);
	}

	/* Read back last frame's stage (one frame latency, no GPU stall). */
	int read = f->stage_idx ^ 1;
	if (f->stage_ready[read]) {
		uint8_t *px;
		uint32_t linesize;
		if (gs_stagesurface_map(f->stage[read], &px, &linesize)) {
			update_curve_from_pixels(f, px, linesize);
			gs_stagesurface_unmap(f->stage[read]);
		}
	}
	gs_stage_texture(f->stage[f->stage_idx], gs_texrender_get_texture(f->small_render));
	f->stage_ready[f->stage_idx] = true;
	f->stage_idx ^= 1;
}

/* ---- Render ------------------------------------------------------------- */

static void morphin_render(void *data, gs_effect_t *unused)
{
	UNUSED_PARAMETER(unused);
	struct morphin_filter *f = data;
	obs_source_t *target = obs_filter_get_target(f->context);
	obs_source_t *parent = obs_filter_get_parent(f->context);
	uint32_t cx = obs_source_get_base_width(target);
	uint32_t cy = obs_source_get_base_height(target);

	bool do_temp = f->custom_color && f->temp_control && f->temperature != 6500;
	bool do_csc = f->custom_color;
	bool do_dc = f->dce_mode == DCE_DYNAMIC_CONTRAST && f->dce_strength > 0;

	if (!target || !parent || !cx || !cy || (!do_temp && !do_csc && !do_dc)) {
		obs_source_skip_video_filter(f->context);
		return;
	}

	const bool prev_srgb = gs_framebuffer_srgb_enabled();
	gs_enable_framebuffer_srgb(false);

	gs_texrender_reset(f->src_render);
	gs_blend_state_push();
	gs_blend_function(GS_BLEND_ONE, GS_BLEND_ZERO);
	if (gs_texrender_begin_with_color_space(f->src_render, cx, cy, GS_CS_SRGB)) {
		struct vec4 clear;
		vec4_zero(&clear);
		gs_clear(GS_CLEAR_COLOR, &clear, 0.0f, 0);
		gs_ortho(0.0f, (float)cx, 0.0f, (float)cy, -100.0f, 100.0f);
		obs_source_video_render(target);
		gs_texrender_end(f->src_render);
	}
	gs_texture_t *tex = gs_texrender_get_texture(f->src_render);

	if (tex && do_dc)
		analyze_frame(f, tex);
	gs_blend_state_pop();

	if (tex) {
		gs_effect_set_texture(gs_effect_get_param_by_name(f->effect, "image"), tex);
		gs_effect_set_vec4(f->p_temp_r, &f->temp_rows[0]);
		gs_effect_set_vec4(f->p_temp_g, &f->temp_rows[1]);
		gs_effect_set_vec4(f->p_temp_b, &f->temp_rows[2]);
		gs_effect_set_float(f->p_use_temp, do_temp ? 1.0f : 0.0f);
		gs_effect_set_vec4(f->p_csc_r, &f->csc_rows[0]);
		gs_effect_set_vec4(f->p_csc_g, &f->csc_rows[1]);
		gs_effect_set_vec4(f->p_csc_b, &f->csc_rows[2]);
		gs_effect_set_float(f->p_use_csc, do_csc ? 1.0f : 0.0f);
		gs_effect_set_texture(f->p_lut, f->lut_tex);
		gs_effect_set_float(f->p_use_dc, (do_dc && f->curve_valid) ? 1.0f : 0.0f);

		gs_blend_state_push();
		gs_blend_function(GS_BLEND_ONE, GS_BLEND_INVSRCALPHA);
		while (gs_effect_loop(f->effect, "Draw"))
			gs_draw_sprite(tex, 0, cx, cy);
		gs_blend_state_pop();
	}

	gs_enable_framebuffer_srgb(prev_srgb);
}

static enum gs_color_space morphin_get_color_space(void *data, size_t count,
						   const enum gs_color_space *preferred_spaces)
{
	UNUSED_PARAMETER(data);
	UNUSED_PARAMETER(count);
	UNUSED_PARAMETER(preferred_spaces);
	return GS_CS_SRGB;
}

/* ---- Properties --------------------------------------------------------- */

static bool custom_color_changed(obs_properties_t *props, obs_property_t *p, obs_data_t *s)
{
	UNUSED_PARAMETER(p);
	bool cc = obs_data_get_bool(s, S_CUSTOM_COLOR);
	bool tc = obs_data_get_bool(s, S_TEMP_CONTROL);
	obs_property_set_visible(obs_properties_get(props, S_TEMP_CONTROL), cc);
	obs_property_set_visible(obs_properties_get(props, S_TEMPERATURE), cc && tc);
	obs_property_set_visible(obs_properties_get(props, S_BRIGHTNESS), cc);
	obs_property_set_visible(obs_properties_get(props, S_HUE), cc);
	obs_property_set_visible(obs_properties_get(props, S_CONTRAST), cc);
	obs_property_set_visible(obs_properties_get(props, S_SATURATION), cc);
	return true;
}

static bool dce_mode_changed(obs_properties_t *props, obs_property_t *p, obs_data_t *s)
{
	UNUSED_PARAMETER(p);
	obs_property_set_visible(obs_properties_get(props, S_DCE_STRENGTH),
				 obs_data_get_int(s, S_DCE_MODE) == DCE_DYNAMIC_CONTRAST);
	return true;
}

static obs_properties_t *morphin_properties(void *data)
{
	UNUSED_PARAMETER(data);
	obs_properties_t *props = obs_properties_create();
	obs_property_t *p;

	p = obs_properties_add_bool(props, S_CUSTOM_COLOR, obs_module_text("CustomColor"));
	obs_property_set_modified_callback(p, custom_color_changed);
	p = obs_properties_add_bool(props, S_TEMP_CONTROL, obs_module_text("ColorTemperatureControl"));
	obs_property_set_modified_callback(p, custom_color_changed);
	p = obs_properties_add_int_slider(props, S_TEMPERATURE, obs_module_text("ColorTemperature"), 1000, 10000,
					  50);
	obs_property_int_set_suffix(p, " K");
	obs_properties_add_int_slider(props, S_BRIGHTNESS, obs_module_text("Brightness"), -100, 100, 1);
	obs_properties_add_int_slider(props, S_HUE, obs_module_text("Hue"), -30, 30, 1);
	obs_properties_add_int_slider(props, S_CONTRAST, obs_module_text("Contrast"), 0, 200, 1);
	obs_properties_add_int_slider(props, S_SATURATION, obs_module_text("Saturation"), 0, 200, 1);

	p = obs_properties_add_list(props, S_DCE_MODE, obs_module_text("DisplayColorEnhancement"),
				    OBS_COMBO_TYPE_LIST, OBS_COMBO_FORMAT_INT);
	obs_property_list_add_int(p, obs_module_text("Disabled"), DCE_DISABLED);
	obs_property_list_add_int(p, obs_module_text("DynamicContrast"), DCE_DYNAMIC_CONTRAST);
	obs_property_set_modified_callback(p, dce_mode_changed);
	obs_properties_add_int_slider(props, S_DCE_STRENGTH, obs_module_text("Strength"), 0, 10, 1);
	return props;
}

static void morphin_defaults(obs_data_t *s)
{
	obs_data_set_default_bool(s, S_CUSTOM_COLOR, true);
	obs_data_set_default_bool(s, S_TEMP_CONTROL, true);
	obs_data_set_default_int(s, S_TEMPERATURE, 6500);
	obs_data_set_default_int(s, S_BRIGHTNESS, 0);
	obs_data_set_default_int(s, S_HUE, 0);
	obs_data_set_default_int(s, S_CONTRAST, 100);
	obs_data_set_default_int(s, S_SATURATION, 100);
	obs_data_set_default_int(s, S_DCE_MODE, DCE_DISABLED);
	obs_data_set_default_int(s, S_DCE_STRENGTH, 5);
}

static struct obs_source_info morphin_coloring_filter = {
	.id = "morphin_coloring_filter",
	.type = OBS_SOURCE_TYPE_FILTER,
	.output_flags = OBS_SOURCE_VIDEO | OBS_SOURCE_SRGB,
	.get_name = morphin_get_name,
	.create = morphin_create,
	.destroy = morphin_destroy,
	.update = morphin_update,
	.get_properties = morphin_properties,
	.get_defaults = morphin_defaults,
	.video_render = morphin_render,
	.video_get_color_space = morphin_get_color_space,
};

bool obs_module_load(void)
{
	obs_register_source(&morphin_coloring_filter);
	return true;
}

const char *obs_module_description(void)
{
	return "Morphin Coloring: AMD Adrenalin Custom Color and Dynamic Contrast for OBS";
}
