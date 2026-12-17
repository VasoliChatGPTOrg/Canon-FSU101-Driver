#pragma once
#include "controller.h"

namespace fsu101 {
enum class Button { unknown, released, start, stop };
inline Button button_state(std::uint8_t raw)
{
    switch (raw) {
    case 0x5c: case 0x7c: return Button::released;
    case 0x54: case 0x74: return Button::start;
    case 0x1c: case 0x3c: return Button::stop;
    default: return Button::unknown;
    }
}
class StartPress {
public:
    bool update(Button sample) {
        if (sample==Button::released) armed_=true;
        if (sample!=Button::start) return false;
        const bool pressed=armed_;
        armed_=false;
        return pressed;
    }
    void reset() { armed_=false; }
private:
    bool armed_=false;
};
template<class Control>
unsigned read_buttons(Control control,std::uint8_t& sample)
{
    std::array<std::uint8_t,1> address{0x87};
    if (auto error=control(VendorControl{0x40,0x89,0x89,0},address)) return error;
    return control(VendorControl{0xc0,0x0c,0x8a,0},std::span(&sample,1));
}
}
