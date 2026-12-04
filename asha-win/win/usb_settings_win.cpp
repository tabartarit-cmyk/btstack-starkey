// Reglages "USB" (plage de volume, seuil d'attenuation numerique).
// Valeurs par defaut du Pico neuf ; pas de carte son USB ici.
#include "usb_common.hpp"

namespace asha
{
USBSettings usb_settings = {};

USBSettings::operator bool() const
{
    return (uac_version == 1 || uac_version == 2)
        && (min_vol <= ASHA_USB_VOL_MAX && min_vol >= ASHA_USB_VOL_MIN_EXT)
        && (max_vol <= ASHA_USB_VOL_MAX && max_vol >= ASHA_USB_VOL_MIN_EXT)
        && (max_vol >= min_vol)
        && (dig_thr >= ASHA_USB_VOL_MIN_EXT && dig_thr < 0);
}
} // namespace asha
