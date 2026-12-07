// Reglages persistants (dans le TLV de BTstack, fichier .tlv sous Windows).
// Reprend runtime_settings.cpp du Pico, sans les registres du watchdog.
#include "runtime_settings.hpp"

namespace asha
{
RuntimeSettings runtime_settings;

void RuntimeSettings::init()
{
    mutex_enter_blocking(&mtx);
    btstack_tlv_get_instance(&tlv_impl, &tlv_ctx);
    get_settings();
    mutex_exit(&mtx);
}

bool RuntimeSettings::get_hci_dump_enabled() { return hci_dump_enabled; }
bool RuntimeSettings::get_full_set_paired() { return full_set_paired; }
USBSettings RuntimeSettings::get_usb_settings() { return usb_settings; }

RuntimeSettings::operator bool()
{
    return (tlv_impl && tlv_ctx && got_settings);
}

void RuntimeSettings::get_settings()
{
    if (!get_tlv_tag(Tag::HCIDump, hci_dump_enabled)) {
        hci_dump_enabled = false;
    }
    if (!get_tlv_tag(Tag::FullSetPaired, full_set_paired)) {
        full_set_paired = false;
    }
    if (!get_tlv_tag(Tag::USBSetting, usb_settings)) {
        usb_settings = USBSettings();
    }
    got_settings = true;
}

bool RuntimeSettings::set_hci_dump_enabled(bool is_enabled)
{
    bool res = false;
    if (hci_dump_enabled != is_enabled) {
        hci_dump_enabled = is_enabled;
        res = store_tlv_tag(Tag::HCIDump, hci_dump_enabled);
    }
    return res;
}

bool RuntimeSettings::set_full_set_paired(bool have_full_set)
{
    bool res = false;
    if (full_set_paired != have_full_set) {
        full_set_paired = have_full_set;
        res = store_tlv_tag(Tag::FullSetPaired, have_full_set);
    }
    return res;
}

bool RuntimeSettings::set_usb_settings(USBSettings const &settings)
{
    bool res = false;
    if (settings && settings != usb_settings) {
        usb_settings = settings;
        res = store_tlv_tag(Tag::USBSetting, usb_settings);
    }
    return res;
}

// Sans objet sous Windows (pas de redemarrage par watchdog).
void RuntimeSettings::defer_hci_dump(bool) {}
void RuntimeSettings::defer_usb_settings(USBSettings const&) {}
void RuntimeSettings::apply_pending_scratch() {}

} // namespace asha
