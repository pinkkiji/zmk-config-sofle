// SPDX-License-Identifier: MIT
// Studio の通信路を、USB 優先にする。
// ZMK は「選んでいる出力先」の通信路でしか Studio に応答しない。そのため、出力が Bluetooth だと USB でつながらない。
// ここでは、USB で PC とつながっている間は、出力先に関係なく USB で応答させる。
// しくみ: CMakeLists.txt で、rpc.c の zmk_endpoints_selected を、この関数に置き換えている。
#include <zephyr/kernel.h>
#include <zmk/endpoints.h>
#include <zmk/event_manager.h>
#include <zmk/events/endpoint_changed.h>

#if IS_ENABLED(CONFIG_ZMK_USB)
#include <zmk/usb.h>
#include <zmk/events/usb_conn_state_changed.h>
#endif

#if IS_ENABLED(CONFIG_ZMK_STUDIO)

struct zmk_endpoint_instance eyelash_studio_endpoint(void) {
    struct zmk_endpoint_instance ep = zmk_endpoints_selected();
#if IS_ENABLED(CONFIG_ZMK_USB) && IS_ENABLED(CONFIG_ZMK_STUDIO_TRANSPORT_UART)
    if (zmk_usb_get_conn_state() == ZMK_USB_CONN_HID) {
        ep.transport = ZMK_TRANSPORT_USB;
    }
#endif
    return ep;
}

#if IS_ENABLED(CONFIG_ZMK_USB)
// USB の抜き差しで、Studio に通信路を選び直させる（rpc.c は endpoint_changed で選び直す）
static int studio_usb_listener(const zmk_event_t *eh) {
    raise_zmk_endpoint_changed((struct zmk_endpoint_changed){.endpoint = zmk_endpoints_selected()});
    return ZMK_EV_EVENT_BUBBLE;
}

ZMK_LISTENER(eyelash_studio_usb, studio_usb_listener);
ZMK_SUBSCRIPTION(eyelash_studio_usb, zmk_usb_conn_state_changed);
#endif

#endif // CONFIG_ZMK_STUDIO
