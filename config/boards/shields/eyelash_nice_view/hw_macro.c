/*
 * ハード内マクロ（1つ）。キーの並びと待ち時間を、キーボードの中に保存して、目印のキーが押されたら、再生する。
 *   目印: コンシューマーページ(0x0C)の使用ID 0xFFF（ふつうのソフトは使わない）。アプリで、好きなキーに割り当てる。
 *   手順の種類: 1=押して離す 2=押したまま 3=離す 4=待つ(ミリ秒)。キーの値は、ZMK のキー入力と同じ（修飾キーは上位8ビット）
 *   速さ: 先頭の手順の rsv が、キーを押している時間と次までの間隔(ミリ秒)。0 は既定の 5
 *   保存: Zephyr settings の "eyelash/hm"。通信（art_usb.c）: 'H'=読む → 'h'、'J'=書く
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include <zephyr/kernel.h>
#include <zephyr/settings/settings.h>

#include "eyelash_art.h"

/* キー入力のイベントは、キーマップを持つ側（左手、または分割でないとき）にしか、組み込まれていない */
#define HM_PLAYBACK (!IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL))

#if HM_PLAYBACK
#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>
#endif

#define HM_TRIGGER_PAGE 0x0C
#define HM_TRIGGER_ID 0x0FFF
#define HM_TRIGGER_USAGE ((HM_TRIGGER_PAGE << 16) | HM_TRIGGER_ID)
#define HM_MAX_HELD 8

static struct art_hm hm; /* 保存してある内容 */
#if HM_PLAYBACK
static bool playing;
static uint8_t idx;
static uint32_t held[HM_MAX_HELD];
static uint8_t nheld;
static bool tap_pending;
static uint32_t tap_val;

static void emit(uint32_t val, bool pressed) { raise_zmk_keycode_state_changed_from_encoded(val, pressed, k_uptime_get()); }

static void hm_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(hm_work, hm_cb);

/* キーを押している時間と、次の手順までの間隔（ミリ秒） */
static uint32_t gap_ms(void) {
    uint32_t g = hm.count ? hm.steps[0].rsv : 0;
    if (g == 0) {
        g = 5;
    }
    return g > 100 ? 100 : g;
}

static void finish(void) {
    /* 押したままのキーが残っていたら、最後に、離す */
    while (nheld > 0) {
        emit(held[--nheld], false);
    }
    playing = false;
}

static void hm_cb(struct k_work *work) {
    if (tap_pending) {
        emit(tap_val, false);
        tap_pending = false;
        k_work_schedule(&hm_work, K_MSEC(gap_ms()));
        return;
    }
    if (idx >= hm.count) {
        finish();
        return;
    }
    const struct art_hm_step *s = &hm.steps[idx++];
    switch (s->type) {
    case ART_HM_TAP:
        emit(s->val, true);
        tap_val = s->val;
        tap_pending = true;
        k_work_schedule(&hm_work, K_MSEC(gap_ms()));
        break;
    case ART_HM_DOWN:
        emit(s->val, true);
        if (nheld < HM_MAX_HELD) {
            held[nheld++] = s->val;
        }
        k_work_schedule(&hm_work, K_MSEC(gap_ms()));
        break;
    case ART_HM_UP:
        emit(s->val, false);
        for (int i = nheld - 1; i >= 0; i--) {
            if (held[i] == s->val) {
                memmove(&held[i], &held[i + 1], (size_t)(nheld - i - 1) * sizeof(held[0]));
                nheld--;
                break;
            }
        }
        k_work_schedule(&hm_work, K_MSEC(gap_ms()));
        break;
    case ART_HM_WAIT:
        k_work_schedule(&hm_work, K_MSEC(s->val > 60000 ? 60000 : s->val));
        break;
    default:
        k_work_schedule(&hm_work, K_MSEC(1));
    }
}

static int hm_listener(const zmk_event_t *eh) {
    const struct zmk_keycode_state_changed *ev = as_zmk_keycode_state_changed(eh);
    if (!ev || !ev->state) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (ev->usage_page == HM_TRIGGER_PAGE && ev->keycode == HM_TRIGGER_ID && !playing && hm.count > 0) {
        playing = true;
        idx = 0;
        nheld = 0;
        tap_pending = false;
        k_work_schedule(&hm_work, K_NO_WAIT);
    }
    return ZMK_EV_EVENT_BUBBLE; /* 目印のキー自体は、そのまま通す（PC は、未定義の使用IDとして、無視する） */
}

ZMK_LISTENER(eyelash_hm, hm_listener);
ZMK_SUBSCRIPTION(eyelash_hm, zmk_keycode_state_changed);
#endif /* HM_PLAYBACK */

const struct art_hm *eyelash_hm(void) { return &hm; }

/* 内容の検査。問題なければ 0 */
static int check(const struct art_hm *m) {
    if (m->count > ART_HM_MAX) {
        return -EINVAL;
    }
    for (uint8_t i = 0; i < m->count; i++) {
        const struct art_hm_step *s = &m->steps[i];
        if (s->type < ART_HM_TAP || s->type > ART_HM_WAIT) {
            return -EINVAL;
        }
        if (s->type != ART_HM_WAIT && (s->val & 0x00ffffff) == HM_TRIGGER_USAGE) {
            return -EINVAL; /* 目印のキー自体を入れると、無限にくり返す */
        }
    }
    return 0;
}

int eyelash_hm_set(const struct art_hm *m) {
#if !HM_PLAYBACK
    return -ENOTSUP; /* 右手は、キーマップを持たないので、再生できない */
#endif
    int r = check(m);
    if (r) {
        return r;
    }
    hm = *m;
    return settings_save_one("eyelash/hm", &hm, 1 + (size_t)hm.count * sizeof(struct art_hm_step));
}

/* 起動時の読み込み（art_cfg.c の settings の受け口から呼ぶ） */
int eyelash_hm_load(size_t len, settings_read_cb read_cb, void *cb_arg) {
    struct art_hm m;
    memset(&m, 0, sizeof(m));
    if (len < 1 || len > sizeof(m)) {
        return -EINVAL;
    }
    if (read_cb(cb_arg, &m, len) != (ssize_t)len) {
        return -EIO;
    }
    if (check(&m) != 0 || len != 1 + (size_t)m.count * sizeof(struct art_hm_step)) {
        return -EINVAL;
    }
    hm = m;
    return 0;
}
