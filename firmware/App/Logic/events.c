#include "events.h"

static const char *const names[EV_COUNT] = {
  "none", "cry_start", "cry_end", "temp_high", "temp_low", "hum_high", "hum_low", "dark", "light", "moved",
  "sensor_fault", "sensor_ok", "ack_local", "boot", "test",
  "net_up", "net_down", "mute", "command", "fault_inject", "clock_set", "limits"};

const char *ev_name(uint8_t t) { return t < EV_COUNT ? names[t] : "?"; }
