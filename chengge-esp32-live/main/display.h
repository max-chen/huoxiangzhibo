#pragma once
#include "protocol.h"
void start_display();
// Called only after a real event or reply update has been persisted.
void display_recorded_event(const live::Event &event);
