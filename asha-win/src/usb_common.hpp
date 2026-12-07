#pragma once

#include <cstdint>

#include "asha_audio.h"

namespace asha
{
    struct USBSettings {
        // Default values of a new Pico (nothing stored in flash yet):
        // UAC2, Min Volume -240, Max Volume 0, Digital Attenuation Below -127
        // (in ASHA steps of 0.375 dB, stored here in 1/256 dB).
        uint16_t uac_version = 2U;
        int16_t min_vol = ASHA_USB_VOL_MIN_EXT;
        int16_t max_vol = ASHA_USB_VOL_MAX;
        // Digital attenuation threshold: levels below it are not sent to the
        // hearing aids as a volume command (their volume stays at this value);
        // the PCM signal is attenuated digitally instead, like a software
        // volume control. The hearing aids cannot go below their own floor
        // (ASHA_USB_VOL_MIN), so a lower threshold behaves like that floor.
        int16_t dig_thr = ASHA_USB_VOL_MIN; // -127 steps

        explicit operator bool() const;
        bool operator==(const USBSettings&) const = default;
    };

    extern USBSettings usb_settings;
}