#pragma once
#include <windows.h>
#include <winioctl.h>
#include <usbscan.h>
#include "controller.h"

namespace fsu101 {
// SEND_USB_REQUEST preserves bRequest. The simpler register IOCTL chooses
// 04h/0Ch from the payload length and loses the scanner's OUT opcode.
template<class Submit>
DWORD vendor_ioctl(VendorControl setup, std::span<std::uint8_t> data, Submit submit)
{
    if (data.size() > UINT16_MAX) return ERROR_INVALID_PARAMETER;
    IO_BLOCK_EX request{};
    request.uOffset = setup.value;
    request.uIndex = setup.index;
    request.bRequest = setup.request;
    request.bmRequestType = setup.type;
    request.fTransferDirectionIn = (setup.type & 0x80) != 0;
    request.uLength = static_cast<unsigned>(data.size());
    request.pbyData = data.data();
    DWORD bytes = 0;
    DWORD error = submit(IOCTL_SEND_USB_REQUEST, &request, sizeof request, data.data(), request.uLength, bytes);
    if (!error && request.fTransferDirectionIn && bytes != data.size()) return ERROR_INVALID_DATA;
    return error;
}
}
