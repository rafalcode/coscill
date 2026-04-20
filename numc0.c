/* From Claude
 * numan_cars.c */
#include <stdio.h>
#include <stdlib.h>
#include <math.h>
#include <string.h>
#include <stdint.h>

/* ── configuration ─────────────────────────────────────────── */
#define SAMPLE_RATE   44100
#define DURATION_SEC  8
#define NUM_SAMPLES   (SAMPLE_RATE * DURATION_SEC)
#define PI            3.14159265358979323846

/* reverb buffer  — about half a second */
#define REVERB_BUF    22050

/* ── WAV header ────────────────────────────────────────────── */
typedef struct /* WavHeader */
{
    char     riff[4];         /* "RIFF"          */
    uint32_t chunk_size;
    char     wave[4];         /* "WAVE"          */
    char     fmt[4];          /* "fmt "          */
    uint32_t subchunk1_size;  /* 16 for PCM      */
    uint16_t audio_format;    /* 1 = PCM         */
    uint16_t num_channels;    /* 1 = mono        */
    uint32_t sample_rate;
    uint32_t byte_rate;
    uint16_t block_align;
    uint16_t bits_per_sample; /* 16              */
    char     data[4];         /* "data"          */
    uint32_t subchunk2_size;
} WavHeader;

static void write_wav_header(FILE *f, uint32_t num_samples)
{
    WavHeader h;
    memset(&h, 0, sizeof(h));
    memcpy(h.riff,  "RIFF", 4);
    memcpy(h.wave,  "WAVE", 4);
    memcpy(h.fmt,   "fmt ", 4);
    memcpy(h.data,  "data", 4);
    h.subchunk1_size  = 16;
    h.audio_format    = 1;
    h.num_channels    = 1;
    h.sample_rate     = SAMPLE_RATE;
    h.bits_per_sample = 16;
    h.block_align     = h.num_channels * h.bits_per_sample / 8;
    h.byte_rate       = SAMPLE_RATE * h.block_align;
    h.subchunk2_size  = num_samples * h.block_align;
    h.chunk_size      = 36 + h.subchunk2_size;
    fwrite(&h, sizeof(h), 1, f);
}

/* ── oscillators ───────────────────────────────────────────── */

/* narrow pulse wave — duty cycle 0..1, 0.25 = reedy Minimoog character */
static double pulse(double phase, double duty)
{
    return (phase < duty) ? 1.0 : -1.0;
}

/* square wave — 50 % duty */
static double square(double phase)
{
    return pulse(phase, 0.5);
}

/* ── all-pass filter (one stage of the phaser) ─────────────── */
typedef struct /* AllPass_t */
{
    double x1, y1;
} AllPass_t;

static double allpass_tick(AllPass_t *ap, double in, double coeff)
{
    double out = coeff * (in - ap->y1) + ap->x1;
    ap->x1 = in;
    ap->y1 = out;
    return out;
}

/* 4-stage phaser — pass the same sample through four all-pass stages  */
#define PHASER_STAGES 4
typedef struct /* Phaser_t */
{
    AllPass_t stage[PHASER_STAGES];
} Phaser_t;

static double phaser_tick(Phaser_t *ph, double in, double coeff)
{
    double s = in;
    for (int i = 0; i < PHASER_STAGES; i++)
        s = allpass_tick(&ph->stage[i], s, coeff);
    /* mix: classic comb-notch phaser sound */
    return 0.7 * in + 0.3 * s;
}

/* ── reverb (Schroeder-style comb + all-pass) ──────────────── */
/* three prime-length feedback comb filters mixed together */
#define COMB1  7919
#define COMB2  5003
#define COMB3  3001
typedef struct /* Reverb_t */
{
    double buf1[COMB1], buf2[COMB2], buf3[COMB3];
    int    p1, p2, p3;
    AllPass_t ap1, ap2;
} Reverb_t;

static double reverb_tick(Reverb_t *rv, double in)
{
    double c1 = rv->buf1[rv->p1];
    double c2 = rv->buf2[rv->p2];
    double c3 = rv->buf3[rv->p3];

    rv->buf1[rv->p1] = in + c1 * 0.82;
    rv->buf2[rv->p2] = in + c2 * 0.78;
    rv->buf3[rv->p3] = in + c3 * 0.72;

    rv->p1 = (rv->p1 + 1) % COMB1;
    rv->p2 = (rv->p2 + 1) % COMB2;
    rv->p3 = (rv->p3 + 1) % COMB3;

    double wet = (c1 + c2 + c3) * 0.33;
    /* two diffusion all-pass stages to smear reflections */
    wet = allpass_tick(&rv->ap1, wet, 0.7);
    wet = allpass_tick(&rv->ap2, wet, 0.6);
    return 0.65 * in + 0.35 * wet;
}

int main(void)
{
    /* base frequency — A3, same register as the Cars riff */
    const double FREQ = 220.0;

    /* oscillator phase accumulators — kept as doubles 0..1 */
    double phase_lead1 = 0.0;   /* Minimoog pulse osc 1 */
    double phase_lead2 = 0.0;   /* Minimoog pulse osc 2, slightly detuned */
    double phase_pad   = 0.0;   /* PolyMoog Vox Humana square osc */

    /* LFOs */
    double lfo_vib_t   = 0.0;   /* vibrato LFO phase (radians) accumulator */
    double lfo_trem_t  = 0.0;   /* tremolo LFO phase (radians) */
    double lfo_phas_t  = 0.0;   /* phaser sweep LFO phase (radians) */

    /* effects */
    Phaser_t phaser;
    memset(&phaser, 0, sizeof(Phaser_t));

    Reverb_t reverb;
    memset(&reverb, 0, sizeof(Reverb_t));

    /* envelope: simple linear attack + exponential decay on the whole note */
    /* You can adjust ATTACK_SAMP to control the fade-in length */
    const int ATTACK_SAMP = SAMPLE_RATE / 10;   /* 100 ms attack */

    /* output buffer */
    int16_t *pcm = (int16_t *)calloc(NUM_SAMPLES, sizeof(int16_t));
    if (!pcm) {
        fprintf(stderr, "out of memory\n");
        return 1;
    }

    for (int t = 0; t < NUM_SAMPLES; t++) {

        /* ── LFO updates ──────────────────────────────── */
        double lfo_vib_rate  = 2.0 * PI * 4.5 / SAMPLE_RATE;   /* 4.5 Hz vibrato  */
        double lfo_trem_rate = 2.0 * PI * 3.1 / SAMPLE_RATE;   /* 3.1 Hz tremolo  */
        double lfo_phas_rate = 2.0 * PI * 0.3 / SAMPLE_RATE;   /* 0.3 Hz phaser   */

        double vibrato = 1.0 + 0.006 * sin(lfo_vib_t);
        double tremolo = 0.82 + 0.18 * sin(lfo_trem_t);
        /* phaser coeff sweeps 0.45 .. 0.95 */
        double phas_coeff = 0.70 + 0.25 * sin(lfo_phas_t);

        lfo_vib_t  += lfo_vib_rate;
        lfo_trem_t += lfo_trem_rate;
        lfo_phas_t += lfo_phas_rate;

        /* ── Layer 1: Minimoog dual-pulse lead ─────────── */
        /* osc2 detuned +0.5 % — the beating is the soul of the sound */
        double freq1 = FREQ;
        double freq2 = FREQ * 1.005;

        phase_lead1 += freq1 / SAMPLE_RATE;
        if(phase_lead1 >= 1.0)
            phase_lead1 -= 1.0;

        phase_lead2 += freq2 / SAMPLE_RATE;
        if(phase_lead2 >= 1.0)
            phase_lead2 -= 1.0;

        double lead = (pulse(phase_lead1, 0.25) + pulse(phase_lead2, 0.25)) * 0.5;

        /* ── Layer 2: PolyMoog Vox Humana pad ──────────── */
        /* square wave + vibrato + tremolo */
        double pad_freq = FREQ * 0.5 * vibrato;  /* one octave below, warbly */
        phase_pad += pad_freq / SAMPLE_RATE;
        if(phase_pad >= 1.0)
            phase_pad -= 1.0;

        double pad = square(phase_pad) * tremolo * 0.55;

        /* ── mix layers ────────────────────────────────── */
        double mixed = lead * 0.70 + pad * 0.40;

        /* soft clip to prevent digital harshness (tanh approximation) */
        double x = mixed * 1.2;
        double clipped = x / (1.0 + fabs(x));   /* fast tanh approx */

        /* ── phaser ─────────────────────────────────────── */
        double phased = phaser_tick(&phaser, clipped, phas_coeff);

        /* ── reverb ─────────────────────────────────────── */
        double wet = reverb_tick(&reverb, phased);

        /* ── amplitude envelope ─────────────────────────── */
        double env = 1.0;
        if (t < ATTACK_SAMP)
            env = (double)t / ATTACK_SAMP;              /* linear attack  */
        /* gentle exponential decay over the whole note */
        env *= exp(-0.25 * (double)t / SAMPLE_RATE);

        double out = wet * env;

        /* clamp and convert to 16-bit */
        double scaled = out * 28000.0;   /* headroom — keeps us off ±32767 */
        if(scaled >  32767.0)
            scaled =  32767.0;
        if(scaled < -32767.0)
            scaled = -32767.0;
        pcm[t] = (int16_t)scaled;
    }

    /* ── write WAV ──────────────────────────────────────────── */
    const char *filename = "numan_cars_sound.wav";
    FILE *f = fopen(filename, "wb");
    if (!f) { fprintf(stderr, "cannot open %s\n", filename); free(pcm); return 1; }

    write_wav_header(f, NUM_SAMPLES);
    fwrite(pcm, sizeof(int16_t), NUM_SAMPLES, f);
    fclose(f);
    free(pcm);

    printf("Written %s  (%d samples, %d sec, 44100 Hz, 16-bit mono)\n",
           filename, NUM_SAMPLES, DURATION_SEC);
    return 0;
}
