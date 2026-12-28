// The page that measures local wireless between two consoles (uds_measure.h): both choose it, everything else goes by
// itself, up to three things to do by hand at the end. Results also in /3ds/katam/wireless.txt.
//
// Before it: no online session, the writer idle, the menu music off, nobody else draws. It ends the debug link while it
// runs and gives the wireless hardware back before it returns. Between frames, on the main thread.
#pragma once
#include <stdbool.h>
#include <stdint.h>

void uds_test_page(const uint8_t build[16]);
int uds_test_line_count(void); // of the last run, for a report
const char *uds_test_line(int i);
