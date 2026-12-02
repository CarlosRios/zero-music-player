#ifndef ZERO_MAIN_HPP
#define ZERO_MAIN_HPP

#include "display_helper.h"
#include "module_common.h"
#include "zero_track_index.hpp"

bool Zero_configure();
ModuleExitReason Zero_runCatalog(DisplayContext* display, Zero::View view);
void Zero_shutdownCatalog();

#endif
