/* RTMS tone generation / detection
 *
 * (C) 2026 by Andreas Eversberg <jolly@eversberg.eu>
 * All Rights Reserved
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#define CHAN dsp->sender->kanal

#include <string.h>
#include <stdlib.h>
#include <math.h>
#include <errno.h>
#include <pthread.h>
#include "../liblogging/logging.h"
#include "../libsample/sample.h"
#include "../libmobile/call.h"
#include "rtms.h"

//#define DEBUG_DEMODULATOR_MF
//#define DEBUG_DEMODULATOR_SUB

/* signaling */
#define MAX_DEVIATION		5000.0
#define MAX_MODULATION		3400.0
#define SPEECH_DEVIATION	2000.0	/* deviation of speech at 1 kHz, also compandor's unaffected level */
#define MF_TONE_DEVIATION	2000.0	/* no emphasis */
#define MF_TONE_MIN_DEVIATION	1000.0	/* no emphasis */
#define MF_TONE_TWIST_DB	6.0	/* dB */
#define MF_TONE_MAX_NOISE	6000.0
#define SUB_TONE_LOW_DEVIATION	400.0	/* no emphasis */
#define SUB_TONE_HIGH_DEVIATION	1260.0	/* no emphasis */
#define SUB_TONE_MIN_DEVIATION	200.0	/* no emphasis */
#define SUB_TONE_TWIST_DB	6.0	/* dB. If there is a second SUB tone below this twist, ignore it */
#define SUB_SHAPE_FREQ		50	/* Hz */
#define MAX_DISPLAY		(MAX_DEVIATION / SPEECH_DEVIATION) /* MAX_DEVIATION */
#define	CUT_OFF_EMPHASIS_RTMS	300.0	//FIXME: use real cut-off / time constant
#define SUB_CUTOFF_H		250.0   /* filter to remove spectrum for adding sub tone */
#define SCRAMBLER_HZ		3719.0	/* carrier frequency of scrambler */

/* table for fast sine generation */
static sample_t dsp_sub_shape[65536];
static sample_t dsp_sub_sine[65536];

/* global init for dsp */
void dsp_init(void)
{
	int i;
	double s, c, r, d;

	LOGP(DDSP, LOGL_DEBUG, "Generating sine table for supervisory signal and dial tone.\n");
	for (i = 0; i < 65536; i++) {
		s = sin((double)i / 65536.0 * 2.0 * M_PI);
		c = cos((double)i / 65536.0 * 2.0 * M_PI);
		/* inverted raised cosine */
		r = (1.0 - c) / 2.0;
		/* scale between low and high level */
		d = SUB_TONE_LOW_DEVIATION + (r * (SUB_TONE_HIGH_DEVIATION - SUB_TONE_LOW_DEVIATION));
		/* supervisor sine */
		dsp_sub_shape[i] =  d / SPEECH_DEVIATION;
		dsp_sub_sine[i] = s;
	}

	compandor_init();
	scrambler_init();
}

#define NUM_MF_TONES		7
#define NUM_SUB_TONES		3
#define MF_TONE_WIDTH		25.0 /* Hz */
#define MF_RECOGNITION_MS	25.0 /* ms */
#define SUB_TONE_WIDTH		7.0 /* Hz */
#define SUB_RECOGNITION_MS	100 /* ms */
#define db2level(db)	pow(10, (double)(db) / 20.0)

static double mf_freq_p[NUM_MF_TONES] = {  562.0,  637.5,  723.0,  820.0,  930.0, 1055.0, 1195.0 };
static double mf_freq_t[NUM_MF_TONES] = { 1124.0, 1275.0, 1446.0, 1640.0, 1860.0, 2110.0, 2390.0 };
static double sub_freq[NUM_SUB_TONES] = { 70.0, 87.0, 104.0 };

static struct dsp_mf_codes mf_codes_paging[] = {
	{ "1",		"Digit 1",	0x01 + 0x04,	false },
	{ "2",		"Digit 2",	0x01 + 0x08,	false },
	{ "3",		"Digit 3",	0x01 + 0x10,	false },
	{ "4",		"Digit 4",	0x01 + 0x20,	false },
	{ "5",		"Digit 5",	0x01 + 0x40,	false },
	{ "6",		"Digit 6",	0x02 + 0x04,	false },
	{ "7",		"Digit 7",	0x02 + 0x08,	false },
	{ "8",		"Digit 8",	0x02 + 0x10,	false },
	{ "9",		"Digit 9",	0x02 + 0x20,	false },
	{ "0",		"Digit 0",	0x02 + 0x40,	false },
	{ "R",		"Repeat Digit",	0x01 + 0x02,	false },
	{ "I",		"Interval 1",	0x08 + 0x40,	false },
	{ "II",		"Interval 2",	0x10 + 0x40,	false },
	{ "III",	"Interval 3",	0x08 + 0x10,	false },
	{ NULL, NULL , 0, false },
};

static struct dsp_mf_codes mf_codes_conversation[] = {
	{ "1",		"Digit 1",	0x01 + 0x04,	false },
	{ "D1",		"Area 1x",	0x01 + 0x04,	true },
	{ "2",		"Digit 2",	0x01 + 0x08,	false },
	{ "D2",		"Area 2x",	0x01 + 0x08,	true },
	{ "3",		"Digit 3",	0x01 + 0x10,	false },
	{ "D3",		"Area 3x",	0x01 + 0x10,	true },
	{ "4",		"Digit 4",	0x01 + 0x20,	false },
	{ "D4",		"Area 4x",	0x01 + 0x20,	true },
	{ "5",		"Digit 5",	0x01 + 0x40,	false },
	{ "D5",		"",		0x01 + 0x40,	true }, /* not used, because there is no area 5x */
	{ "6",		"Digit 6",	0x02 + 0x04,	false },
	{ "D1R",	"Area 1x",	0x02 + 0x04,	true },
	{ "7",		"Digit 7",	0x02 + 0x08,	false },
	{ "D2R",	"Area 2x",	0x02 + 0x08,	true },
	{ "8",		"Digit 8",	0x02 + 0x10,	false },
	{ "D3R",	"Area 3x",	0x02 + 0x10,	true },
	{ "9",		"Digit 9",	0x02 + 0x20,	false },
	{ "D4R",	"Area 4x",	0x02 + 0x20,	true },
	{ "0",		"Digit 0",	0x02 + 0x40,	false },
	{ "D5R",	"",		0x02 + 0x40,	true }, /* not used, because there is no area 5x */
	{ "R",		"Repeat Digit",	0x01 + 0x02,	false },
	{ "II",		"Seize",	0x04 + 0x08,	false },
	{ "FIO",	"Originating",	0x04 + 0x10,	false },
	{ "FIR",	"Receiving",	0x08 + 0x10,	false },
	{ "IMS",	"Start Number",	0x04 + 0x20,	false },
	{ "FMS",	"Stop Number",	0x08 + 0x20,	false },
	{ "H",		"Hold",		0x10 + 0x20,	false },
	{ "K",		"Answer",	0x04 + 0x40,	false },
	{ "C",		"Clear",	0x08 + 0x40,	false },
	{ NULL, NULL , 0, false },
};

int dsp_init_sender(rtms_dsp_t *dsp, sender_t *sender, double samplerate, bool paging, bool test_silence)
{
	double mf_tone_amplitudes[NUM_MF_TONES];
	double mf_tone_widths[NUM_MF_TONES];
	double sub_tone_widths[NUM_MF_TONES];
	int i, t, f1, f2;
	int rc;

	/* set modulation parameters */
	sender_set_fm(sender, MAX_DEVIATION, MAX_MODULATION, SPEECH_DEVIATION, MAX_DISPLAY);

	memset(dsp, 0, sizeof(*dsp));
	dsp->sender = sender;
	dsp->samplerate = samplerate;
	dsp->test_silence = test_silence;

	LOGP_CHAN(DDSP, LOGL_DEBUG, "Init DSP for Transceiver.\n");

	/* attack (3ms) and recovery time (13.5ms) according to NMT specs */
	setup_compandor(&dsp->cstate, 8000, 3.0, 13.5);
	dsp->compandor = true;

	/* detector basics */
	dsp->mf_recognition_ms = MF_RECOGNITION_MS;
	dsp->sub_recognition_ms = SUB_RECOGNITION_MS;
	dsp->ms_per_sample = 1000.0 / samplerate;
	dsp->mf_detect_code = NULL;
	dsp->sub_detect_tone = 0;

	dsp->mf_codes = (paging) ? mf_codes_paging : mf_codes_conversation;

	/* Generate tone matix for decoder. */
	dsp->mf_decode_two = calloc(NUM_MF_TONES * NUM_MF_TONES, sizeof(*dsp->mf_decode_two));
	if (!dsp->mf_decode_two)
		goto error;
	for (i = 0; dsp->mf_codes[i].code; i++) {
		if (dsp->mf_codes[i].is_alias)
			continue;
		f1 = f2 = -1;
		for (t = 0; t < NUM_MF_TONES; t++) {
			if (!(dsp->mf_codes[i].mask & (0x01 << t)))
				continue;
			if (f1 < 0) {
				f1 = t;
				continue;
			}
			if (f2 < 0) {
				f2 = t;
				continue;
			}
			LOGP_CHAN(DDSP, LOGL_ERROR, "MF code '%s' (%s) has more than 2 frequencies. Please fix!\n", dsp->mf_codes[i].code, dsp->mf_codes[i].description);
			abort();
		}
		if (f2 < 0) {
			LOGP_CHAN(DDSP, LOGL_ERROR, "MF code '%s' (%s) has not 2 frequencies. Please fix!\n", dsp->mf_codes[i].code, dsp->mf_codes[i].description);
		}
		if (f1 >= 0 && f2 >= 0) {
			dsp->mf_decode_two[f1 * NUM_MF_TONES + f2] = &dsp->mf_codes[i];
			dsp->mf_decode_two[f2 * NUM_MF_TONES + f1] = &dsp->mf_codes[i];
		}
	}

	/* all levels are relative to speech level */
	for (t = 0; t < NUM_MF_TONES; t++) {
		mf_tone_amplitudes[t] = MF_TONE_DEVIATION / SPEECH_DEVIATION;
		mf_tone_widths[t] = MF_TONE_WIDTH;
	}
	dsp->mf_min_deviation_sq = pow(MF_TONE_MIN_DEVIATION, 2);
	dsp->mf_twist_ampl_sq = pow(db2level(MF_TONE_TWIST_DB), 2);
	dsp->mf_max_noise_sq = pow(MF_TONE_MAX_NOISE, 2);
	for (t = 0; t < NUM_SUB_TONES; t++) {
		sub_tone_widths[t] = SUB_TONE_WIDTH;
	}
	dsp->sub_min_deviation_sq = pow(SUB_TONE_MIN_DEVIATION, 2); /* minimum level */
	dsp->sub_high_th_deviation_sq = pow((SUB_TONE_HIGH_DEVIATION + SUB_TONE_LOW_DEVIATION) / 2, 2); /* threshold between high and low tone */
	dsp->sub_twist_ampl_sq = pow(db2level(SUB_TONE_TWIST_DB), 2);

	dsp->mf_freq = (paging) ? mf_freq_p : mf_freq_t;

	/* init MF modulator */
	dsp->mf_mod = mf_mod_init(samplerate, NUM_MF_TONES, dsp->mf_freq, mf_tone_amplitudes);
	if (!dsp->mf_mod)
		goto error;

	/* init MF demodulator */
	dsp->mf_demod = mf_demod_init(samplerate, NUM_MF_TONES, dsp->mf_freq, mf_tone_widths);
	if (!dsp->mf_mod)
		goto error;

	/* init sub tone modulator */
	for (i = 0; i < NUM_SUB_TONES; i++)
		dsp->sub_tone_phaseshift65536[i] = 65536.0 / (samplerate / sub_freq[i]);
	dsp->sub_shape_phaseshift65536 = 65536.0 / (samplerate / SUB_SHAPE_FREQ);

	/* init sub tone demodulator */
	dsp->sub_demod = mf_demod_init(samplerate, NUM_SUB_TONES, sub_freq, sub_tone_widths);
	if (!dsp->mf_mod)
		goto error;

	/* remove frequencies of supervisory spectrum:
	 * TX = remove low frequencies from speech to be transmitted
	 * RX = remove received supervisory signal
	 */
	iir_highpass_init(&dsp->sub_tx_hp, SUB_CUTOFF_H, samplerate, 2);
	iir_highpass_init(&dsp->sub_rx_hp, SUB_CUTOFF_H, samplerate, 2);

        /* init scrambler for shrinked audio */
        scrambler_setup(&dsp->scrambler_tx, SCRAMBLER_HZ, samplerate);
        scrambler_setup(&dsp->scrambler_rx, SCRAMBLER_HZ, samplerate);

	/* we don't know anything about frequency response, so we use NMT defaults */
	rc = init_emphasis(&dsp->estate, samplerate, CUT_OFF_EMPHASIS_RTMS, CUT_OFF_HIGHPASS_DEFAULT, CUT_OFF_LOWPASS_DEFAULT);
	if (rc < 0)
		goto error;
	rc = init_emphasis(&dsp->mf_estate, samplerate, CUT_OFF_EMPHASIS_RTMS, CUT_OFF_HIGHPASS_DEFAULT, CUT_OFF_LOWPASS_DEFAULT);
	if (rc < 0)
		goto error;

	/* add measurements */
	dsp->dmp_mf_deviation = display_measurements_add(&sender->dispmeas, "MF tone devi.", "%.0f Hz", DISPLAY_MEAS_AVG, DISPLAY_MEAS_LEFT, 0.0, 4000.0, 2000.0);
	dsp->dmp_sub_deviation = display_measurements_add(&sender->dispmeas, "Sub tone devi.", "%.0f Hz", DISPLAY_MEAS_AVG, DISPLAY_MEAS_LEFT, 0.0, 2000.0, 400.0);

	return 0;

error:
	return -EINVAL;
}

void dsp_cleanup_sender(rtms_dsp_t *dsp)
{
	LOGP_CHAN(DDSP, LOGL_DEBUG, "Cleanup DSP instance.\n");

	/* free FM modulator */
	if (dsp->mf_mod) {
		mf_mod_exit(dsp->mf_mod);
		dsp->mf_mod = NULL;
	}

	/* free FM demodulator */
	if (dsp->mf_demod) {
		mf_demod_exit(dsp->mf_demod);
		dsp->mf_demod = NULL;
	}

	/* free sub demodulator */
	if (dsp->sub_demod) {
		mf_demod_exit(dsp->sub_demod);
		dsp->sub_demod = NULL;
	}

	/* free decoder matrix */
	if (dsp->mf_decode_two) {
		free(dsp->mf_decode_two);
		dsp->mf_decode_two = NULL;
	}
}

/*
 * MF tone encoder
 */

/* set given digit with duration (ms) or continuously (0) */
int dsp_set_code(rtms_dsp_t *dsp, const char *code, double duration)
{
	struct dsp_mf_codes *codes = dsp->mf_codes;
	int i;

	if (!code) {
		dsp->mf_code_mask = 0x00;
		LOGP_CHAN(DDSP, LOGL_DEBUG, "Remove MF code\n");
		return 0;
	}

	for (i = 0; codes[i].code; i++) {
		if (!strcasecmp(codes[i].code, code)) {
			dsp->mf_code_mask = codes[i].mask;
			dsp->mf_code_duration = (int)(dsp->samplerate * duration);
			if (duration)
				LOGP_CHAN(DDSP, LOGL_DEBUG, "Set MF code='%s' (%s) duration=%.0fms (mask = 0x%02x)\n", code, codes[i].description, 1000.0 * duration, dsp->mf_code_mask);
			else
				LOGP_CHAN(DDSP, LOGL_DEBUG, "Set MF code='%s' (%s) duration=continuous (mask = 0x%02x)\n", code, codes[i].description, dsp->mf_code_mask);
			return 0;
		}
	}

	LOGP_CHAN(DDSP, LOGL_ERROR, "MF code '%s' does not exist.\n", code);

	return -EINVAL;
}

/* determine which tones to be modulated, get next tone, if elapsed */
static int assemble_tones(rtms_dsp_t *dsp, uint32_t *mask, int length)
{
	int i;

	for (i = 0; i < length; i++) {
		if (!dsp->mf_code_mask) {
			rtms_send_code_complete(dsp);
			return i;
		}
		*mask++ = dsp->mf_code_mask;
		if (dsp->mf_code_duration) {
			/* count down duration, if tones is not continuous */
			if (!(--dsp->mf_code_duration)) {
				dsp->mf_code_mask = 0;
				rtms_send_code_complete(dsp);
				return i;
			}
		}
	}

	return i;
}

static int mf_send(rtms_dsp_t *dsp, sample_t *sample, int length)
{
	uint32_t mask[length];
	int count;

	count = assemble_tones(dsp, mask, length);
	mf_mod(dsp->mf_mod, mask, sample, count, 0);

	return count;
}

/*
 * MF tone decoder
 */

/* determine which tone is played */
static void detect_mf(rtms_dsp_t *dsp, sample_t *sample, sample_t **levels_squared, int length)
{
	struct dsp_mf_codes **decode_two = dsp->mf_decode_two;
	int f1, f2, f3;
	double f1_level_squared, f2_level_squared, f3_level_squared;
	double f1_deviation_squared, f2_deviation_squared, f3_deviation_squared;
	double level_squared;
	const char *code, *description;
	int s, t;

	for (s = 0; s < length; s++) {
		dsp->mf_level_mean += sample[s];
		dsp->mf_level_rms += sample[s] * sample[s];
		dsp->mf_level_count++;
		/* only perform tone detection/muting every millisecond */
		dsp->mf_ms_interval += dsp->ms_per_sample;
		if (dsp->mf_ms_interval < 1.0)
			continue;
		dsp->mf_ms_interval -= 1.0;
		dsp->mf_level_mean /= dsp->mf_level_count;
		level_squared = (dsp->mf_level_rms / dsp->mf_level_count - dsp->mf_level_mean * dsp->mf_level_mean) * SPEECH_DEVIATION * SPEECH_DEVIATION;
		dsp->mf_level_count = 0;
		dsp->mf_level_mean = 0.0;
		dsp->mf_level_rms = 0.0;

#ifdef DEBUG_DEMODULATOR_MF
		for (t = 0; t < dsp->mf_demod->tones; t++) {
			char level[40];
			int deviation;
			memset(level, 32, sizeof(level));
			deviation = roundf(sqrt(levels_squared[t][s]) * SPEECH_DEVIATION);
			if (deviation >= 0 && deviation/100 < (int)sizeof(level))
				level[deviation/100] = '*';
			level[sizeof(level)-1]=0;
			printf("%s=%02d|", level, deviation/100);
		}
		printf("\n");
#endif

		/* find the MF tone which is the loudest */
		f1 = -1;
		f1_level_squared = -1.0;
		for (t = 0; t < NUM_MF_TONES; t++) {
			if (levels_squared[t][s] > f1_level_squared) {
				f1_level_squared = levels_squared[t][s];
				f1 = t;
			}
		}
		/* find the MF tone which is the second loudest */
		f2 = -1;
		f2_level_squared = -1.0;
		for (t = 0; t < NUM_MF_TONES; t++) {
			if (t == f1)
				continue;
			if (levels_squared[t][s] > f2_level_squared) {
				f2_level_squared = levels_squared[t][s];
				f2 = t;
			}
		}
		/* find the MF tone which is the third loudest */
		f3 = -1;
		f3_level_squared = -1.0;
		for (t = 0; t < NUM_MF_TONES; t++) {
			if (t == f1 || t == f2)
				continue;
			if (levels_squared[t][s] > f3_level_squared) {
				f3_level_squared = levels_squared[t][s];
				f3 = t;
			}
		}

		/* convert level (relative to speech) into frequency deviation */
		f1_deviation_squared = f1_level_squared * SPEECH_DEVIATION * SPEECH_DEVIATION;
		f2_deviation_squared = f2_level_squared * SPEECH_DEVIATION * SPEECH_DEVIATION;
		f3_deviation_squared = f3_level_squared * SPEECH_DEVIATION * SPEECH_DEVIATION;

		/* now check if the minimum level is reached */
		if (f1 >= 0 && f1_deviation_squared < dsp->mf_min_deviation_sq)
			f1 = -1;
		if (f2 >= 0 && f2_deviation_squared < dsp->mf_min_deviation_sq)
			f2 = -1;
		/* there shall be no other tone */
		if (f3 >= 0 && f3_deviation_squared >= dsp->mf_min_deviation_sq)
			f1 = f2 = -1;
		/* now check if the level is too noisy */
		if (level_squared >dsp->mf_max_noise_sq)
			f1 = f2 = -1;

#ifdef DEBUG_DEMODULATOR_MF
		printf("f1=%.0f (%.0f Hz deviation)  f2=%.0f (%.0f Hz deviation)\n", (f1 >= 0) ? dsp->mf_freq[f1] : 0, sqrt(f1_deviation_squared), (f2 >= 0) ? dsp->mf_freq[f2] : 0, sqrt(f2_deviation_squared));
#endif
		/* check if no, one or two tones are detected */
		if (f1 < 0 || f2 < 0) {
			code = NULL;
			description = "";
		} else {
			if (f2_deviation_squared * dsp->mf_twist_ampl_sq < f1_deviation_squared) {
				code = NULL;
				description = "";
			} else {
				if (decode_two[f1 * NUM_MF_TONES + f2]) {
					code = decode_two[f1 * NUM_MF_TONES + f2]->code;
					description = decode_two[f1 * NUM_MF_TONES + f2]->description;
				} else {
					code = NULL;
					description = "";
				}
			}
		}

		/* display level */
		if (code)
			display_measurements_update(dsp->dmp_mf_deviation, sqrt((f1_deviation_squared + f2_deviation_squared) / 2), 0.0);

		/* some change in code */
		if (dsp->mf_detect_code != code) {
			if (dsp->mf_recognition_count == 0) {
				if (code)
					LOGP_CHAN(DDSP, LOGL_DEBUG, "Detected change of MF code '%s' (%s) deviation %.0f, %.0f Hz, wait to become stable.\n", code, description, sqrt(f1_deviation_squared), sqrt(f2_deviation_squared));
				else
					LOGP_CHAN(DDSP, LOGL_DEBUG, "Detected cease of MF code, wait to become stable.\n");
			}
			if (dsp->mf_recognition_count < dsp->mf_recognition_ms) {
				dsp->mf_recognition_count++;
			} else {
				/* chang is stable detected */
				dsp->mf_recognition_count = 0;
				dsp->mf_detect_code = code;
				if (code)
					LOGP_CHAN(DDSP, LOGL_DEBUG, "Detected new MF code '%s' (%s) deviation %.0f Hz.\n", code, description, sqrt(f1_deviation_squared));
				else
					LOGP_CHAN(DDSP, LOGL_DEBUG, "MF code ceased.\n");
				rtms_receive_code(dsp, code, description, sqrt(f1_deviation_squared));
			}
		} else {
			dsp->mf_recognition_count = 0;
		}
	}
}

static void mf_receive(rtms_dsp_t *dsp, sample_t *sample, int length)
{
	sample_t b1[length], b2[length], b3[length], b4[length], b5[length], b6[length], b7[length];
	sample_t *levels_squared[NUM_MF_TONES] = { b1, b2, b3, b4, b5, b6, b7 };

	mf_demod(dsp->mf_demod, sample, length, levels_squared);
	detect_mf(dsp, sample, levels_squared, length);
}

/*
 * sub tone encoder
 */

void dsp_set_tone(rtms_dsp_t *dsp, int tone)
{
	if (tone != dsp->sub_tone) {
		if (tone)
			LOGP_CHAN(DDSP, LOGL_INFO, "DSP sub tone ON: %d\n", tone);
		else
			LOGP_CHAN(DDSP, LOGL_INFO, "DSP sub tone OFF\n");
		dsp->sub_tone = tone;

		/* reset sub tone detection */
		dsp->sub_recognition_count = 0;
		dsp->sub_detect_tone = 0;
	}
}

/* Generate audio stream with supervisory signal. Keep phase for next call of function. */
static void sub_send(rtms_dsp_t *dsp, sample_t *samples, int length, bool high)
{
        double tone_phaseshift, tone_phase;
        double shape_phaseshift, shape_phase;
	double s;
        int i;

        tone_phaseshift = dsp->sub_tone_phaseshift65536[dsp->sub_tone - 1];
        tone_phase = dsp->sub_tone_phase65536;
        shape_phaseshift = dsp->sub_shape_phaseshift65536;
        shape_phase = dsp->sub_shape_phase65536;

	for (i = 0; i < length; i++) {
		s = dsp_sub_sine[(uint16_t)tone_phase];
		*samples++ += s * dsp_sub_shape[(uint16_t)shape_phase];
		/* shift tone phase */
		tone_phase += tone_phaseshift;
		if (tone_phase >= 65536.0)
			tone_phase -= 65536.0;
		/* shift shape phase */
		if (high) {
			if (shape_phase != 32768.0) {
				shape_phase += shape_phaseshift;
				if (shape_phase >= 32768.0)
					shape_phase = 32768.0;
			}
		} else {
			if (shape_phase != 0.0) {
				shape_phase += shape_phaseshift;
				if (shape_phase >= 65536.0)
					shape_phase = 0.0;
			}
		}
	}

        dsp->sub_tone_phase65536 = tone_phase;
        dsp->sub_shape_phase65536 = shape_phase;
}

/*
 * sub tone decoder
 */

#define SUB_INTERVAL_MS 10

/* determine which tone is played */
static void detect_sub(rtms_dsp_t *dsp, sample_t **levels_squared, int length)
{
	double f1_level_squared, f2_level_squared;
	double f1_deviation_squared, f2_deviation_squared;
	int tone1, tone2;
	bool high;
	int s, t;

	for (s = 0; s < length; s++) {
		/* only perform tone detection/muting every 10 milliseconds */
		dsp->sub_ms_interval += dsp->ms_per_sample;
		if (dsp->sub_ms_interval < (double)SUB_INTERVAL_MS)
			continue;
		dsp->sub_ms_interval -= (double)SUB_INTERVAL_MS;

#ifdef DEBUG_DEMODULATOR_SUB
		for (t = 0; t < dsp->sub_demod->tones; t++) {
			char level[40];
			int deviation;
			memset(level, 32, sizeof(level));
			deviation = roundf(sqrt(levels_squared[t][s]) * SPEECH_DEVIATION);
			if (deviation >= 0 && deviation/100 < (int)sizeof(level))
				level[deviation/100] = '*';
			level[sizeof(level)-1]=0;
			printf("%s=%02d|", level, deviation/100);
		}
		printf("\n");
#endif

		/* find the sub tone which is the loudest */
		tone1 = 0;
		f1_level_squared = -1.0;
		for (t = 0; t < NUM_SUB_TONES; t++) {
			if (levels_squared[t][s] > f1_level_squared) {
				f1_level_squared = levels_squared[t][s];
				tone1 = t + 1;
			}
		}

		/* find the sub tone which is the second loudest */
		tone2 = 0;
		f2_level_squared = -1.0;
		for (t = 0; t < NUM_SUB_TONES; t++) {
			if (tone1  == t + 1)
			       continue;
			if (levels_squared[t][s] > f2_level_squared) {
				f2_level_squared = levels_squared[t][s];
				tone2 = t + 1;
			}
		}

		/* convert level (relative to speech) into frequency deviation */
		f1_deviation_squared = f1_level_squared * SPEECH_DEVIATION * SPEECH_DEVIATION;
		f2_deviation_squared = f2_level_squared * SPEECH_DEVIATION * SPEECH_DEVIATION;

		/* now check if there is a second tone too high (noise). */
		if (tone1 && tone2 && f2_deviation_squared * dsp->sub_twist_ampl_sq > f1_deviation_squared)
			tone1 = 0;

		/* now check if the minimum level is reached */
		if (tone1 && f1_deviation_squared < dsp->sub_min_deviation_sq)
			tone1 = 0;

		/* check if tone is a high tone */
		high = false;
		if (tone1 && f1_deviation_squared > dsp->sub_high_th_deviation_sq)
			high = true;

#ifdef DEBUG_DEMODULATOR_SUB
		printf("freq1=%.0f (%.0f Hz deviation) freq1=%.0f (%.0f Hz deviation) \n", (tone1) ? sub_freq[tone1] : 0, sqrt(f1_deviation_squared), (tone2) ? sub_freq[tone2] : 0, sqrt(f2_deviation_squared));
#endif

		/* display level */
		display_measurements_update(dsp->dmp_sub_deviation, sqrt(f1_deviation_squared), 0.0);

		/* some change in tone */
		if (dsp->sub_detect_tone != tone1 || dsp->sub_detect_high != high) {
			if (dsp->sub_recognition_count == 0) {
				if (tone1)
					LOGP_CHAN(DDSP, LOGL_DEBUG, "Detected change of sub tone (%d) %s deviation %.0f Hz, wait to become stable.\n", tone1, (high) ? "high" : "low", sqrt(f1_deviation_squared));
				else
					LOGP_CHAN(DDSP, LOGL_DEBUG, "Detected cease of sub tone, wait to become stable.\n");
			}
			if (dsp->sub_recognition_count < dsp->sub_recognition_ms)
				dsp->sub_recognition_count += SUB_INTERVAL_MS;
			else {
				/* sign digit detected */
				dsp->sub_recognition_count = 0;
				dsp->sub_detect_tone = tone1;
				dsp->sub_detect_high = high;
				if (tone1)
					LOGP_CHAN(DDSP, LOGL_DEBUG, "Detected new sub tone '%d' or level '%s' (%.0f Hz deviation).\n", tone1, (high) ? "high" : "low", sqrt(f1_deviation_squared));
				else
					LOGP_CHAN(DDSP, LOGL_DEBUG, "Sub tone ceased.\n");
				rtms_receive_sub(dsp, tone1, high, sqrt(f1_deviation_squared));
			}
		} else {
			dsp->sub_recognition_count = 0;
		}
	}
}

static void sub_receive(rtms_dsp_t *dsp, sample_t *sample, int length)
{
	sample_t b1[length], b2[length], b3[length];
	sample_t *levels_squared[NUM_SUB_TONES] = { b1, b2, b3 };

	mf_demod(dsp->sub_demod, sample, length, levels_squared);
	detect_sub(dsp, levels_squared, length);
}

/*
 * audio handling
 */

/* Process received audio stream from radio unit. */
void sender_receive(sender_t *sender, sample_t *samples, int length, double __attribute__((unused)) rf_level_db)
{
	rtms_t *rtms = (rtms_t *) sender;
	rtms_dsp_t *dsp = &rtms->dsp;
	sample_t *spl;
	int pos;
	int i;

	/* detect tone only when mobile phone is transmitting (and we send our tone) */
	if (dsp->sub_tone)
		sub_receive(dsp, samples, length);

	/* MF tones */
	mf_receive(dsp, samples, length);

	/* we must have audio mode for both ways and a call */
	if ((dsp->mode == DSP_MODE_AUDIO || dsp->mode == DSP_MODE_AUDIO_METER)
	    && rtms->callref) {
		int count;

		/* remove sub tone, this also removes DC */
		iir_process(&dsp->sub_rx_hp, samples, length);
		/* do de-emphasis, if we do not unscramble */
		if (dsp->de_emphasis && !dsp->scrambler)
			de_emphasis(&dsp->estate, samples, length);
		/* unscramble */
		if (dsp->scrambler)
			scrambler(&dsp->scrambler_rx, samples, length);
		count = samplerate_downsample(&sender->srstate, samples, length);
		/* expand */
		if (dsp->compandor)
			expand_audio(&dsp->cstate, samples, count);
		/* mute */
		if (dsp->mute)
			memset(samples, 0, sizeof(*samples) * count);
		/* send frame up */
		spl = dsp->sender->rxbuf;
		pos = dsp->sender->rxbuf_pos;
		for (i = 0; i < count; i++) {
			spl[pos++] = samples[i];
			if (pos == 160) {
				call_up_audio(rtms->callref, spl, 160);
				pos = 0;
			}
		}
		dsp->sender->rxbuf_pos = pos;
	} else
		dsp->sender->rxbuf_pos = 0;
}

/* Provide stream of audio toward radio unit */
void sender_send(sender_t *sender, sample_t *samples, uint8_t *power, int length)
{
	rtms_t *rtms = (rtms_t *) sender;
	rtms_dsp_t *dsp = &rtms->dsp;
	int count, input_num;

	memset(power, 1, length);

	if (dsp->test_silence) {
		memset(samples, 0, sizeof(*samples) * length);
		return;
	}

again:
	switch (dsp->mode) {
	case DSP_MODE_AUDIO:
	case DSP_MODE_AUDIO_METER:
		input_num = samplerate_upsample_input_num(&sender->srstate, length);
		{
			int16_t spl[input_num];
			jitter_load_samples(&sender->dejitter, (uint8_t *)spl, input_num, sizeof(*spl), jitter_conceal_s16, NULL);
			int16_to_samples_speech(samples, spl, input_num);
		}
		/* compress */
		if (dsp->compandor)
			compress_audio(&dsp->cstate, samples, input_num);
		samplerate_upsample(&sender->srstate, samples, input_num, samples, length);
		/* do pre-emphasis, if we do not scramble */
		if (dsp->pre_emphasis && !dsp->scrambler)
			pre_emphasis(&dsp->estate, samples, length);
		/* scramble */
		if (dsp->scrambler)
			scrambler(&dsp->scrambler_tx, samples, length);
		/* remove specrtum for sub tone */
		iir_process(&dsp->sub_tx_hp, samples, length);
		/* add sub tone to sample buffer */
		if (dsp->sub_tone)
			sub_send(dsp, samples, length, (dsp->mode == DSP_MODE_AUDIO_METER));
		break;
        case DSP_MODE_CODE:
		/* Encode if there is a tone. */
		if (dsp->mf_code_mask) {
			count = mf_send(dsp, samples, length);
			/* According to the service manual of the MB45, we need to de-emphasis, before we scamble.
			 * The phone will unscramble and then do pre-emphasis before decoding. */
			if (dsp->scrambler) {
				de_emphasis(&dsp->mf_estate, samples, length);
				scrambler(&dsp->scrambler_tx, samples, length);
			}
		} else {
			memset(samples, 0, sizeof(*samples) * length);
			count = length;
		}
		/* send MF tones, there is always a tone in tone mode */
		/* add supervisory to sample buffer */
		if (dsp->sub_tone)
			sub_send(dsp, samples, count, false);
		samples += count;
		length -= count;
		/* proceed with next tone/state, if any */
                if (length)
			goto again;
		break;
        }
}

const char *rtms_dsp_mode_name[] = {
	"CODE",
	"AUDIO",
	"AUDIO/METER",
};

void dsp_set_mode(rtms_dsp_t *dsp, enum dsp_mode mode)
{
	if (mode != dsp->mode) {
		LOGP_CHAN(DDSP, LOGL_INFO, "DSP mode %s -> %s\n", rtms_dsp_mode_name[dsp->mode], rtms_dsp_mode_name[mode]);
		dsp->mode = mode;
	}
	if ((mode == DSP_MODE_AUDIO || mode == DSP_MODE_AUDIO_METER) && (dsp->mode != DSP_MODE_AUDIO && dsp->mode != DSP_MODE_AUDIO_METER))
		jitter_reset(&dsp->sender->dejitter);
}

enum dsp_mode dsp_get_mode(rtms_dsp_t *dsp)
{
	return dsp->mode;
}

void dsp_set_scramber(rtms_dsp_t *dsp, bool scrambler)
{
	if (scrambler != dsp->scrambler) {
		LOGP_CHAN(DDSP, LOGL_INFO, "DSP scrambler %s\n", (scrambler) ? "ON" : "OFF");
		dsp->scrambler = scrambler;
	}
}

void dsp_set_mute(rtms_dsp_t *dsp, bool mute)
{
	if (mute != dsp->mute) {
		LOGP_CHAN(DDSP, LOGL_INFO, "DSP mute %s\n", (mute) ? "ON" : "OFF");
		dsp->mute = mute;
	}
}

/*
 * call control
 */

/* Receive audio from call instance. */
void call_down_audio(void *decoder, void *decoder_priv, int callref, uint16_t sequence, uint8_t marker, uint32_t timestamp, uint32_t ssrc, uint8_t *payload, int payload_len)
{
	sender_t *sender;
	rtms_t *rtms;

	for (sender = sender_head; sender; sender = sender->next) {
		rtms = (rtms_t *) sender;
		if (rtms->callref == callref)
			break;
	}
	if (!sender)
		return;

	if (rtms->dsp.mode == DSP_MODE_AUDIO || rtms->dsp.mode == DSP_MODE_AUDIO_METER) {
		jitter_frame_t *jf;
		jf = jitter_frame_alloc(decoder, decoder_priv, payload, payload_len, marker, sequence, timestamp, ssrc);
		if (jf)
			jitter_save(&rtms->sender.dejitter, jf);
	}
}

void call_down_clock(void) {}

