#pragma once

bool outrun_engine_init(void);
void outrun_engine_tick(void);
void outrun_engine_reset(void);

void outrun_fps_set(unsigned long loop_fps, unsigned long drawn_fps);
void outrun_fps_overlay(void);
