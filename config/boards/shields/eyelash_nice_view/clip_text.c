/*
 * クリップ貼り付け。PC のクリップボードの文字を、キーボードの中（メモリ）に一時的に入れておいて、
 * 別の端末に切り替えたあと、目印のキーが押されたら、1文字ずつ打ち込む。
 *   目印: コンシューマーページ(0x0C)の使用ID 0xFFE。アプリで、好きなキーに割り当てる（もう一度押すと、途中で止まる）
 *   文字の持ち方: 1文字 = 1バイト。下位7ビット = キーボードの使用ID（0x07ページ）、最上位ビット = Shift を押す。
 *     JIS のキーのために、0x7E = 0x87（ろ）、0x7F = 0x89（￥）に読み替える。0 は何もしない。
 *     どの文字をどのキーにするか（US / JIS の配列）は、アプリが決めて送る（このファームは配列を知らない）
 *   通信: ZMK Studio の独自機能 "eyelash_clip"（USB でも Bluetooth でも使える）。中身は、生のバイト列
 *     要求 [命令, ...]  応答 [命令, 状態, ...]  状態: 0=成功 1=不正 2=大きすぎる 3=打っている最中
 *     1=情報        → [1, 0, 版, 文字数(2), 容量(2), 間隔ms, 打っている最中]
 *     2=始める      [2, 全体の長さ(2), 間隔ms]  → 中身を空にして、受け取る準備
 *     3=書く        [3, 位置(2), データ...]    → 最後まで揃うと、使える状態になる
 *     4=消す  5=打つ（試し用）  6=止める
 *   保存: メモリだけ（電源を切る・深いスリープで消える。保存領域を傷めない）
 * SPDX-License-Identifier: MIT
 */
#include <string.h>
#include <zephyr/kernel.h>

/* キー入力のイベントは、キーマップを持つ側（左手、または分割でないとき）にしか、組み込まれていない */
#define CLIP_PLAYBACK (!IS_ENABLED(CONFIG_ZMK_SPLIT) || IS_ENABLED(CONFIG_ZMK_SPLIT_ROLE_CENTRAL))

#if CLIP_PLAYBACK

#include <zmk/event_manager.h>
#include <zmk/events/keycode_state_changed.h>

#if IS_ENABLED(CONFIG_ZMK_STUDIO_RPC)
#include <pb_encode.h>
#include <zmk/studio/custom.h>
#endif

#define CLIP_CAP 4096
#define CLIP_VERSION 1
#define CLIP_TRIGGER_PAGE 0x0C
#define CLIP_TRIGGER_ID 0x0FFE
#define CLIP_MOD_LSFT 0x02 /* 修飾キーのビット（キー入力の値の上位8ビット） */

static uint8_t clip[CLIP_CAP];
static uint16_t clip_len;    /* 使える状態の長さ。0 は、空 */
static uint16_t clip_expect; /* 受け取り中の、全体の長さ */
static uint8_t clip_gap = 8; /* キーを押している時間と、次までの間隔（ミリ秒） */

static volatile bool playing;
static volatile bool stop_req;
static uint16_t pos;
static bool up_pending;
static uint32_t cur_val;

static void emit(uint32_t val, bool pressed) { raise_zmk_keycode_state_changed_from_encoded(val, pressed, k_uptime_get()); }

static uint32_t val_of(uint8_t b) {
    uint8_t id = b & 0x7F;
    if (id == 0x7E) {
        id = 0x87;
    } else if (id == 0x7F) {
        id = 0x89;
    }
    uint32_t v = ((uint32_t)0x07 << 16) | id;
    if (b & 0x80) {
        v |= ((uint32_t)CLIP_MOD_LSFT << 24);
    }
    return v;
}

static void clip_cb(struct k_work *work);
static K_WORK_DELAYABLE_DEFINE(clip_work, clip_cb);

static void clip_cb(struct k_work *work) {
    if (up_pending) {
        emit(cur_val, false);
        up_pending = false;
        k_work_schedule(&clip_work, K_MSEC(clip_gap));
        return;
    }
    if (stop_req || pos >= clip_len) {
        playing = false;
        stop_req = false;
        return;
    }
    uint8_t b = clip[pos++];
    if ((b & 0x7F) == 0) {
        k_work_schedule(&clip_work, K_MSEC(1));
        return;
    }
    cur_val = val_of(b);
    emit(cur_val, true);
    up_pending = true;
    k_work_schedule(&clip_work, K_MSEC(clip_gap));
}

static void start_play(void) {
    if (playing || clip_len == 0) {
        return;
    }
    playing = true;
    stop_req = false;
    pos = 0;
    up_pending = false;
    k_work_schedule(&clip_work, K_NO_WAIT);
}

static int clip_listener(const zmk_event_t *eh) {
    const struct zmk_keycode_state_changed *ev = as_zmk_keycode_state_changed(eh);
    if (!ev || !ev->state) {
        return ZMK_EV_EVENT_BUBBLE;
    }
    if (ev->usage_page == CLIP_TRIGGER_PAGE && ev->keycode == CLIP_TRIGGER_ID) {
        if (playing) {
            stop_req = true; /* 打っている途中で、もう一度押すと、止まる */
        } else {
            start_play();
        }
    }
    return ZMK_EV_EVENT_BUBBLE; /* 目印のキー自体は、そのまま通す（未定義の使用IDとして、相手は無視する） */
}

ZMK_LISTENER(eyelash_clip, clip_listener);
ZMK_SUBSCRIPTION(eyelash_clip, zmk_keycode_state_changed);

#if IS_ENABLED(CONFIG_ZMK_STUDIO_RPC)

static uint8_t rbuf[16];
static uint8_t rlen;

static bool clip_encode_resp(pb_ostream_t *stream, const pb_field_t *field, void *const *arg) {
    return pb_encode_tag_for_field(stream, field) && pb_encode_string(stream, rbuf, rlen);
}

static struct zmk_rpc_custom_subsystem_meta clip_meta = {
    .ui_urls = NULL,
    .ui_urls_count = 0,
    .security = ZMK_STUDIO_RPC_HANDLER_UNSECURED,
};

ZMK_RPC_CUSTOM_SUBSYSTEM(eyelash_clip, &clip_meta, clip_rpc_handle);

static bool clip_rpc_handle(const zmk_custom_CallRequest *req, pb_callback_t *res) {
    const uint8_t *p = req->payload.bytes;
    size_t n = req->payload.size;
    uint8_t st = 0;
    uint8_t cmd = n > 0 ? p[0] : 0;
    rlen = 2;

    switch (cmd) {
    case 1: /* 情報 */
        rbuf[2] = CLIP_VERSION;
        rbuf[3] = clip_len & 0xFF;
        rbuf[4] = clip_len >> 8;
        rbuf[5] = CLIP_CAP & 0xFF;
        rbuf[6] = CLIP_CAP >> 8;
        rbuf[7] = clip_gap;
        rbuf[8] = playing ? 1 : 0;
        rlen = 9;
        break;
    case 2: { /* 始める */
        if (n < 3) {
            st = 1;
        } else if (playing) {
            st = 3;
        } else {
            uint16_t total = p[1] | ((uint16_t)p[2] << 8);
            if (total > CLIP_CAP) {
                st = 2;
            } else {
                clip_len = 0;
                clip_expect = total;
                if (n >= 4 && p[3] >= 1 && p[3] <= 100) {
                    clip_gap = p[3];
                }
            }
        }
        break;
    }
    case 3: { /* 書く */
        if (n < 4) {
            st = 1;
        } else if (playing) {
            st = 3;
        } else {
            uint16_t off = p[1] | ((uint16_t)p[2] << 8);
            size_t dn = n - 3;
            if ((size_t)off + dn > clip_expect) {
                st = 1;
            } else {
                memcpy(&clip[off], &p[3], dn);
                if ((size_t)off + dn == clip_expect) {
                    clip_len = clip_expect; /* 最後まで揃った */
                }
            }
        }
        break;
    }
    case 4: /* 消す */
        if (playing) {
            stop_req = true;
        }
        clip_len = 0;
        clip_expect = 0;
        break;
    case 5: /* 打つ（試し用） */
        if (clip_len == 0) {
            st = 1;
        } else if (playing) {
            st = 3;
        } else {
            start_play();
        }
        break;
    case 6: /* 止める */
        stop_req = true;
        break;
    default:
        st = 1;
    }

    rbuf[0] = cmd;
    rbuf[1] = st;
    res->funcs.encode = clip_encode_resp;
    res->arg = NULL;
    return true;
}

#endif /* CONFIG_ZMK_STUDIO_RPC */

#else /* !CLIP_PLAYBACK */
/* 右手は、キーマップを持たないので、何もしない */
typedef int eyelash_clip_text_unused_t;
#endif
