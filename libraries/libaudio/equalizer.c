#include <ciel/media.h>

/* Q10 amplitude at integer dB steps, interpolated once per block. */
static int amplitude(int gain, int band)
{
    static const uint16_t levels[] = {
        16, 18, 20, 23, 26, 29, 32, 36, 41, 46, 51, 58, 65, 72, 81, 91,
        102, 115, 129, 145, 162, 182, 204, 229, 257, 289, 324, 363, 408, 457,
        513, 576, 646, 725, 813, 913, 1024, 1149, 1289, 1446, 1623, 1821,
        2043, 2292, 2572, 2886, 3238, 3633, 4077, 4574, 5132, 5758, 6461,
        7249, 8134
    };
    band = band < -12 ? -12 : band > 12 ? 12 : band;
    gain = gain < -3600 ? -3600 : gain > 1800 ? 1800 : gain;
    int position = 3600 + gain + band * 100;
    if (position <= 0)
        return levels[0];
    if (position >= 5400)
        return levels[54];
    int i = position / 100;
    return levels[i] + ((levels[i+1] - levels[i]) * (position % 100) + 50) / 100;
}

int ciel_replaygain_db(const ciel_replaygain_t *levels, unsigned mode)
{
    if (!levels || (mode != CIEL_GAIN_TRACK && mode != CIEL_GAIN_ALBUM))
        return 0;
    int album = mode == CIEL_GAIN_ALBUM && (levels->present & CIEL_GAIN_ALBUM);
    if (!album && !(levels->present & CIEL_GAIN_TRACK))
        return 0;
    int gain = album ? levels->album : levels->track;
    unsigned peak = album && levels->album_peak ? levels->album_peak : levels->track_peak;
    gain = gain < -3600 ? -3600 : gain > 1800 ? 1800 : gain;
    if (!peak)
        return gain;
    /* Search the mixer's actual quantized curve, not a second log table. */
    unsigned ceiling = 1024000000u / peak;
    int low = -3600;
    while (low < gain) {
        int mid = low + (gain - low + 1) / 2;
        if ((unsigned)amplitude(mid, 0) <= ceiling)
            low = mid;
        else
            gain = mid - 1;
    }
    return low;
}

void ciel_audio_equalize(ciel_eq_t *eq, int16_t *samples, unsigned frames, unsigned rate,
                         int track_gain, int bass, int mid, int treble)
{
    if (!samples || !eq || rate < 8000 || rate > 48000)
        return;
    int a = amplitude(track_gain, bass), b = amplitude(track_gain, mid);
    int c = amplitude(track_gain, treble);
    int flat = a == b && b == c;
    if (flat) {
        *eq = (ciel_eq_t){0};
        if (a == 1024)
            return;
    }
    /* Two one-pole low passes, near 150 Hz and 3 kHz. Keep eight
     * fractional bits in each channel; the residual bands sum to input. */
    int low = 128 * 942 / (rate + 942), upper = 128 * 18850 / (rate + 18850);
    while (frames--) {
        for (int ch = 0; ch < 2; ch++, samples++) {
            int x = *samples, value = x * c;
            if (!flat) {
                eq->low[ch] += (x * 256 - eq->low[ch]) * low / 128;
                eq->upper[ch] += (x * 256 - eq->upper[ch]) * upper / 128;
                value += (eq->low[ch] / 256) * (a - b) + (eq->upper[ch] / 256) * (b - c);
            }
            value /= 1024;
            *samples = value < -32768 ? -32768 : value > 32767 ? 32767 : value;
        }
    }
}
