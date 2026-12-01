"""Checks vn/wine/dsound-mixer-fast.patch's cp_run_fast against Wine's own per-sample loop.

cp_fields_noresample in the patch splits a run at the buffer end, wraps looping buffers and zero-fills past the end of
non-looping ones; an off-by-one there clicks at every loop point of every looping BGM. This takes the patch's hunks for
get_current_sample, cp_run_fast, vnbox_dsound_convert and cp_fields_noresample, applies them to Wine 11.0's code below
(the hunks must still match it), compiles the result next to the unpatched code with the get/put functions of
dlls/dsound/dsound_convert.c, and compares the output buffers byte for byte over a sweep of formats, buffer lengths,
positions (wrapping, at or past the end, several lengths past it) and committed sample counts.

Needs a C compiler (cc). Run: python3 vn/test_dsound_mixer_fast.py
"""

import os
import re
import shutil
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path

PATCH = Path(__file__).resolve().parent / "wine" / "dsound-mixer-fast.patch"

# dlls/dsound/mixer.c of Wine 11.0, get_current_sample and cp_fields_noresample
UPSTREAM = """\
static inline float get_current_sample(const IDirectSoundBufferImpl *dsb,
        BYTE *buffer, DWORD buflen, DWORD mixpos, DWORD channel)
{
    if (mixpos >= buflen && !(dsb->playflags & DSBPLAY_LOOPING))
        return 0.0f;
    return dsb->get(dsb, buffer + (mixpos % buflen), channel);
}

static UINT cp_fields_noresample(IDirectSoundBufferImpl *dsb, UINT count)
{
    UINT istride = dsb->pwfx->nBlockAlign;
    UINT ostride = dsb->device->pwfx->nChannels * sizeof(float);
    UINT committed_samples = 0;
    DWORD channel, i;

    if (!secondarybuffer_is_audible(dsb))
        return count;

    if(dsb->use_committed) {
        committed_samples = (dsb->writelead - dsb->committed_mixpos) / istride;
        committed_samples = committed_samples <= count ? committed_samples : count;
    }

    for (i = 0; i < committed_samples; i++)
        for (channel = 0; channel < dsb->mix_channels; channel++)
            dsb->put(dsb, i * ostride, channel, get_current_sample(dsb, dsb->committedbuff,
                dsb->writelead, dsb->committed_mixpos + i * istride, channel));

    for (; i < count; i++)
        for (channel = 0; channel < dsb->mix_channels; channel++)
            dsb->put(dsb, i * ostride, channel, get_current_sample(dsb, dsb->buffer->memory,
                dsb->buflen, dsb->sec_mixpos + i * istride, channel));

    return count;
}
"""

HARNESS_HEAD = r"""
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

typedef unsigned char BYTE;
typedef uint32_t DWORD;
typedef unsigned int UINT;
typedef int BOOL;
typedef int16_t SHORT;
typedef int64_t LONG64;
#define TRUE 1
#define FALSE 0
#define DSBPLAY_LOOPING 1

typedef struct IDirectSoundBufferImpl IDirectSoundBufferImpl;
typedef float (*bitsgetfunc)(const IDirectSoundBufferImpl *, BYTE *, DWORD);
typedef void (*bitsputfunc)(const IDirectSoundBufferImpl *, DWORD, DWORD, float);
struct format { UINT nBlockAlign, nChannels; };
struct device { struct format *pwfx; float *tmp_buffer; };
struct memory { BYTE *memory; };
struct IDirectSoundBufferImpl
{
    struct format *pwfx;
    struct device *device;
    UINT mix_channels;
    bitsgetfunc get;
    bitsputfunc put, put_aux;
    DWORD playflags, writelead, committed_mixpos, buflen, sec_mixpos;
    BOOL use_committed;
    BYTE *committedbuff;
    struct memory *buffer;
};

static BOOL secondarybuffer_is_audible(const IDirectSoundBufferImpl *dsb) { return TRUE; }

/* dsound_convert.c (little endian) */
static float get16(const IDirectSoundBufferImpl *dsb, BYTE *base, DWORD channel)
{
    return *(const SHORT *)(base + 2 * channel) / (float)0x8000;
}
static float getieee32(const IDirectSoundBufferImpl *dsb, BYTE *base, DWORD channel)
{
    return *(const float *)(base + 4 * channel);
}
static float get_unused(const IDirectSoundBufferImpl *dsb, BYTE *base, DWORD channel) { abort(); }
static const bitsgetfunc getbpp[5] = {get_unused, get16, get_unused, get_unused, getieee32};
static void putieee32(const IDirectSoundBufferImpl *dsb, DWORD pos, DWORD channel, float value)
{
    *(float *)((BYTE *)dsb->device->tmp_buffer + pos + sizeof(float) * channel) = value;
}
static void put_mono2stereo(const IDirectSoundBufferImpl *dsb, DWORD pos, DWORD channel, float value)
{
    dsb->put_aux(dsb, pos, 0, value);
    dsb->put_aux(dsb, pos, 1, value);
}
"""

HARNESS_MAIN = r"""
static unsigned rng = 12345;
static unsigned next(void) { rng = rng * 1103515245u + 12345u; return rng >> 8; }

static void fill(BYTE *p, DWORD len, BOOL s16)
{
    DWORD i;
    if (s16) for (i = 0; i + 2 <= len; i += 2) *(SHORT *)(p + i) = (SHORT)next();
    else for (i = 0; i + 4 <= len; i += 4) *(float *)(p + i) = (float)((int)(next() & 0xffff) - 0x8000) / 4096.0f;
}

int main(void)
{
    enum { MAXF = 64, SLACK = 16 };
    static const UINT counts[] = {0, 1, 5, 17, 40};
    long cases = 0;
    int s16, dup, loop, channels, extra, frames, pos, ci, commit;

    for (s16 = 0; s16 < 2; s16++)
    for (channels = 1; channels <= 2; channels++)
    for (dup = 0; dup <= (channels == 1); dup++)
    for (loop = 0; loop < 2; loop++)
    for (frames = 1; frames <= 9; frames += 2)
    for (extra = 0; extra < 2; extra++)
    for (pos = 0; pos < 8; pos++)
    for (ci = 0; ci < (int)(sizeof(counts) / sizeof(counts[0])); ci++)
    for (commit = 0; commit < 4; commit++)
    {
        UINT istride = channels * (s16 ? 2 : 4), ochannels = channels + dup, count = counts[ci];
        DWORD buflen = frames * istride + extra * (istride / 2), writelead;
        static const int posfrac[8] = {0, 1, 2, 3, 4, 7, 9, 13}; /* quarters of buflen */
        struct format in = {istride, channels}, out = {0, ochannels};
        static float tmp_fast[MAXF * 2 + SLACK], tmp_ref[MAXF * 2 + SLACK];
        BYTE main_buf[MAXF * 8 + SLACK], committed[MAXF * 8 + SLACK];
        struct memory mem = {main_buf};
        struct device dev = {&out, NULL};
        IDirectSoundBufferImpl dsb;

        memset(&dsb, 0, sizeof(dsb));
        dsb.pwfx = &in;
        dsb.device = &dev;
        dsb.mix_channels = channels;
        dsb.get = getbpp[s16 ? 1 : 4];
        dsb.put = dup ? put_mono2stereo : putieee32;
        dsb.put_aux = putieee32;
        dsb.playflags = loop ? DSBPLAY_LOOPING : 0;
        dsb.buffer = &mem;
        dsb.buflen = buflen;
        dsb.sec_mixpos = posfrac[pos] * buflen / 4;
        /* commit 0: none; 1: fewer than count; 2: exactly count; 3: more than count */
        dsb.use_committed = commit != 0;
        dsb.committedbuff = committed;
        dsb.committed_mixpos = (next() % 3) * istride;
        writelead = dsb.committed_mixpos + (commit == 1 ? count / 2 : commit == 2 ? count : count + 3) * istride;
        dsb.writelead = writelead;
        fill(main_buf, sizeof(main_buf), s16);
        fill(committed, sizeof(committed), s16);

        memset(tmp_fast, 0x7f, sizeof(tmp_fast));
        memset(tmp_ref, 0x7f, sizeof(tmp_ref));
        dev.tmp_buffer = tmp_fast;
        cp_fields_noresample(&dsb, count);
        dev.tmp_buffer = tmp_ref;
        ref_cp_fields_noresample(&dsb, count);
        cases++;
        if (memcmp(tmp_fast, tmp_ref, sizeof(tmp_fast)))
        {
            UINT i;
            for (i = 0; i < MAXF * 2 + SLACK && !memcmp(&tmp_fast[i], &tmp_ref[i], sizeof(float)); i++);
            printf("MISMATCH s16=%d channels=%d dup=%d loop=%d buflen=%u sec_mixpos=%u count=%u use_committed=%d "
                   "committed_mixpos=%u writelead=%u: float %u is %g, Wine's loop gives %g\n", s16, channels, dup, loop,
                   buflen, dsb.sec_mixpos, count, dsb.use_committed, dsb.committed_mixpos, dsb.writelead, i,
                   tmp_fast[i], tmp_ref[i]);
            return 1;
        }
    }
    printf("%ld cases identical\n", cases);
    return 0;
}
"""


def patched_region():
    """UPSTREAM with the patch's hunks that apply to it; fails when they no longer match."""
    text = UPSTREAM
    applied = 0
    hunks = re.split(r"^@@[^\n]*\n", PATCH.read_text(), flags=re.M)[1:]
    for hunk in hunks:
        old, new = [], []
        for line in hunk.split("\n"):
            if line.startswith(("diff ", "--- ", "+++ ")):
                break
            tag, body = line[:1], line[1:]
            if tag in (" ", ""):
                old.append(body)
                new.append(body)
            elif tag == "-":
                old.append(body)
            elif tag == "+":
                new.append(body)
        while old and old[-1] == "" and new and new[-1] == "":  # the split's trailing empty line
            old.pop()
            new.pop()
        old_text, new_text = "\n".join(old) + "\n", "\n".join(new) + "\n"
        if old_text in text:
            text = text.replace(old_text, new_text, 1)
            applied += 1
    return text, applied


class CpRunFastTest(unittest.TestCase):
    def test_same_output_as_wines_loop(self):
        cc = os.environ.get("CC") or shutil.which("cc") or shutil.which("gcc")
        if not cc:
            self.skipTest("no C compiler")
        patched, applied = patched_region()
        self.assertEqual(applied, 2, "the get_current_sample and cp_fields_noresample hunks no longer match Wine 11.0")
        self.assertIn("cp_run_fast(dsb, dsb->committedbuff", patched)
        reference = UPSTREAM.replace("get_current_sample", "ref_get_current_sample").replace(
            "cp_fields_noresample", "ref_cp_fields_noresample")
        source = HARNESS_HEAD + patched + reference + HARNESS_MAIN
        with tempfile.TemporaryDirectory() as tmp:
            c, exe = Path(tmp) / "mixer_fast.c", Path(tmp) / "mixer_fast"
            c.write_text(source)
            subprocess.run([cc, "-O2", "-w", "-o", str(exe), str(c)], check=True)
            try:  # a run split that makes no progress loops forever
                run = subprocess.run([str(exe)], capture_output=True, text=True, timeout=30)
            except subprocess.TimeoutExpired:
                self.fail("cp_run_fast did not finish (a run of 0 frames loops forever)")
        self.assertEqual(run.returncode, 0, run.stdout + run.stderr)
        self.assertIn("cases identical", run.stdout)


if __name__ == "__main__":
    unittest.main()
