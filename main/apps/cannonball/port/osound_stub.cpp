/*
 * Muted sound stubs for Solana OS reduced mode.
 * Replaces engine/audio/osound*.cpp + hwaudio/* so YM2151 LUTs (~70 KB flash)
 * and the soft synth stay out of the 4 MB OTA image.
 */

#include "engine/audio/osoundint.hpp"
#include "engine/audio/osound.hpp"

OSoundInt osoundint;
OSound osound;

OSoundInt::OSoundInt()
{
    pcm = NULL;
    ym = NULL;
    pcm_ram = NULL;
    has_booted = false;
    sounds_queued = 0;
    sound_head = sound_tail = sound_counter = 0;
    audio_ticks = 0;
    for (int i = 0; i < 8; i++) {
        engine_data[i] = 0;
    }
}

OSoundInt::~OSoundInt() {}

void OSoundInt::init()
{
    has_booted = false;
    reset();
}

void OSoundInt::reset()
{
    sound_counter = 0;
    sound_head = 0;
    sound_tail = 0;
    sounds_queued = 0;
    audio_ticks = 0;
}

void OSoundInt::tick() {}
void OSoundInt::play_queued_sound() {}
void OSoundInt::queue_sound_service(uint8_t /*snd*/) {}
void OSoundInt::queue_sound(uint8_t /*snd*/) {}
void OSoundInt::queue_clear() { sounds_queued = 0; }
void OSoundInt::add_to_queue(uint8_t /*snd*/) {}

OSound::OSound() {}
OSound::~OSound() {}
void OSound::init(YM2151 * /*ym*/, uint8_t * /*pcm_ram*/) {}
void OSound::tick() {}
