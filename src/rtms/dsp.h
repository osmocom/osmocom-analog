
#include "../libemphasis/emphasis.h"
#include "../libcompandor/compandor.h"
#include "../libscrambler/scrambler.h"
#include "../libmf/mf.h"

/* fsk modes of transmission */
enum dsp_mode {
	DSP_MODE_CODE = 0,	/* sending signaling */
	DSP_MODE_AUDIO,		/* stream audio */
	DSP_MODE_AUDIO_METER,	/* stream audio, sending metering pulse */
};

struct dsp_mf_codes {
	const char	*code;
	const char	*description;
	uint32_t	mask;
	bool		is_alias;
};

typedef struct rtms_dsp {
	sender_t	*sender;
	double		samplerate;
	double		ms_per_sample;		/* what fraction of a millisecond does a sample last */

	/* general states */
	enum dsp_mode	mode;
	bool		mute;
	bool		test_silence;

	/* emphasis */
	bool		pre_emphasis;		/* enabled */
	bool		de_emphasis;		/* enabled */
	emphasis_t	estate;
	emphasis_t	mf_estate;		/* emphasis for MF tones */

	/* scrambler */
	bool		scrambler;		/* enabled, emphasis disabled */
	scrambler_t	scrambler_rx;
	scrambler_t	scrambler_tx;

	/* compandor */
	bool		compandor;		/* enabled (should be always) */
	compandor_t	cstate;

	/* mf tones */
	double		mf_level_mean;		/* calculate noise level */
	double		mf_level_rms;
	int		mf_level_count;
	double		*mf_freq;		/* list of tones */
	struct dsp_mf_codes **mf_decode_two;	/* decode matrix */
	mf_mod_t	*mf_mod;
	mf_demod_t	*mf_demod;
	double		mf_ms_interval;		/* milli second counter */
	double		mf_min_deviation_sq;	/* minimum deviation to detect a tone */
	double		mf_twist_ampl_sq;	/* maximum twist between two tones */
	double		mf_max_noise_sq;	/* maximum noise allowd during MF tone */
	const char	*mf_detect_code;	/* latest detected tone or none */
	int		mf_recognition_ms;	/* how long the detected tone must sustain. */
	int		mf_recognition_count;	/* count for recognition time */
	struct	dsp_mf_codes *mf_codes;		/* list of codes to encode */
	uint32_t	mf_code_mask;		/* tone mask of current code beeing transmitted */
	double		mf_code_duration;	/* duration of current code beeing transmitted */

	/* sub tones */
	int		sub_print;		/* counts when to print result */
	mf_demod_t	*sub_demod;
	double		sub_ms_interval;	/* milli second counter */
	iir_filter_t	sub_tx_hp;		/* filters away the sub tone */
	iir_filter_t	sub_rx_hp;		/* filters away the sub tone */
	double		sub_min_deviation_sq;	/* minimum deviation to detect tone */
	double		sub_high_th_deviation_sq;/* threshold for high tone */
	double		sub_twist_ampl_sq;	/* twist between two tones for noise detection */
	int		sub_detect_tone;	/* latest detected tone or none */
	bool		sub_detect_high;	/* latest tone is high level or not */
	int		sub_recognition_ms;	/* how long the detected tone must sustain. */
	int		sub_recognition_count;	/* count for recognition time */
	int		sub_tone;		/* current tone player (0 = off) */
	double		sub_tone_phaseshift65536[4];/* how much the phase of sine wave changes per sample */
	double		sub_tone_phase65536;	/* current phase */
	double		sub_shape_phaseshift65536;/* how much the phase of shape changes per sample */
	double		sub_shape_phase65536;	/* current phase */

	/* display measurements */
	dispmeasparam_t	*dmp_mf_deviation;
	dispmeasparam_t	*dmp_sub_deviation;
} rtms_dsp_t;

void dsp_init(void);
int dsp_init_sender(rtms_dsp_t *dsp, sender_t *sender, double samplerate, bool paging, bool test_silence);
void dsp_cleanup_sender(rtms_dsp_t *dsp);
int dsp_set_code(rtms_dsp_t *dsp, const char *code, double duration);
int dsp_send_tones(rtms_dsp_t *dsp, sample_t *sample, int length);
void dsp_set_mode(rtms_dsp_t *dsp, enum dsp_mode mode);
enum dsp_mode dsp_get_mode(rtms_dsp_t *dsp);
void dsp_set_tone(rtms_dsp_t *dsp, int tone);
void dsp_set_scramber(rtms_dsp_t *dsp, bool scrambler);
void dsp_set_mute(rtms_dsp_t *dsp, bool mute);

