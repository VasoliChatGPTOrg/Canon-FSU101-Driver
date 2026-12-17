#pragma once
#include "backend.h"
namespace fsu101 {
// Returns clockwise quarter turns. Retains placement on missing language data,
// weak recognition, cancellation or timeout.
unsigned text_orientation(const Frame& frame,const std::atomic_bool& cancelled);
}
