/* OPL synth omitted — audio is --no-sound on BP26 (~9.6 KB flash saved). */
#include "opl.h"

void adlib_init(Bit32u samplerate)
{
    (void)samplerate;
}

void adlib_write(Bitu idx, Bit8u val)
{
    (void)idx;
    (void)val;
}

void adlib_getsample(Bit16s *sndptr, Bits numsamples)
{
    if (sndptr && numsamples > 0) {
        for (Bits i = 0; i < numsamples; i++) {
            sndptr[i] = 0;
        }
    }
}

Bitu adlib_reg_read(Bitu port)
{
    (void)port;
    return 0;
}

void adlib_write_index(Bitu port, Bit8u val)
{
    (void)port;
    (void)val;
}
