/* LDS music player omitted with OPL stubs (~5.5 KB flash saved). */
#include "lds_play.h"

bool playing;
bool songlooped;

bool lds_load(FILE *f, unsigned int music_offset, unsigned int music_size)
{
    (void)f;
    (void)music_offset;
    (void)music_size;
    playing = false;
    songlooped = false;
    return false;
}

void lds_free(void)
{
}

void lds_rewind(void)
{
    playing = false;
    songlooped = false;
}

int lds_update(void)
{
    return 0;
}

void lds_playsound(int inst_number, int channel_number, int tunehigh)
{
    (void)inst_number;
    (void)channel_number;
    (void)tunehigh;
}

void lds_setregs(unsigned char reg, unsigned char val)
{
    (void)reg;
    (void)val;
}

void lds_setregs_adv(unsigned char reg, unsigned char mask, unsigned char val)
{
    (void)reg;
    (void)mask;
    (void)val;
}
