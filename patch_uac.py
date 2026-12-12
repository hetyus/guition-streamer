from pathlib import Path
import sys, re

def patch(p):
    s=p.read_text(encoding='utf-8')
    if 'GUITION_UAC_QUEUE_V1' in s:
        print('Already patched:',p); return
    def rep(a,b,n=1):
        nonlocal s
        if s.count(a)!=n: raise RuntimeError('Unexpected source: '+a[:100])
        s=s.replace(a,b)
    rep('static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;', '''static portMUX_TYPE s_mux = portMUX_INITIALIZER_UNLOCKED;
/* GUITION_UAC_QUEUE_V1: producer and consumer own separate buffers. */
#define GQ_CAP 8192
static uint8_t gq[GQ_CAP];
static size_t gq_r, gq_w, gq_used;
static uint32_t gq_dropped;
static portMUX_TYPE gq_mux = portMUX_INITIALIZER_UNLOCKED;
uint32_t guition_uac_dropped(void) {
    portENTER_CRITICAL(&gq_mux);
    uint32_t n = gq_dropped;
    portEXIT_CRITICAL(&gq_mux);
    return n;
}
static void gq_reset(void) {
    portENTER_CRITICAL(&gq_mux);
    gq_r = gq_w = gq_used = 0;
    portEXIT_CRITICAL(&gq_mux);
}''')
    rep('s_uac_device->spk_data_size = 0;', 'gq_reset();',3) if False else None
    # Replace only interface resets, not consumer tail.
    rep('s_uac_device->spk_data_size = 0;\n        s_uac_device->spk_active = false;', 's_uac_device->spk_active = false;\n        gq_reset();')
    rep('s_uac_device->spk_data_size = 0;\n        s_uac_device->spk_resolution', 'gq_reset();\n        s_uac_device->spk_resolution')
    rep('100 * CONFIG_UAC_SPK_NEW_PLAY_INTERVAL','1000LL * CONFIG_UAC_SPK_NEW_PLAY_INTERVAL')
    rep('new_play = true;\n        tud_audio_n_clear_ep_out_ff(func_id);','new_play = true;\n        gq_reset();\n        tud_audio_n_clear_ep_out_ff(func_id);')
    rep('s_uac_device->spk_data_size = tud_audio_n_read(func_id, s_uac_device->spk_buf, bytes_require);\n    xTaskNotifyGive(s_uac_device->spk_task_handle);', '''size_t n = tud_audio_n_read(func_id, s_uac_device->spk_buf, bytes_require);
    portENTER_CRITICAL(&gq_mux);
    if (n <= GQ_CAP - gq_used) {
        size_t first = n < GQ_CAP - gq_w ? n : GQ_CAP - gq_w;
        memcpy(gq + gq_w, s_uac_device->spk_buf, first);
        memcpy(gq, s_uac_device->spk_buf + first, n - first);
        gq_w = (gq_w + n) % GQ_CAP;
        gq_used += n;
    } else {
        gq_dropped += n;
    }
    portEXIT_CRITICAL(&gq_mux);
    if (s_uac_device->spk_task_handle) xTaskNotifyGive(s_uac_device->spk_task_handle);''')
    a=s.index('static void usb_spk_task(void *pvParam)'); b=s.index('\n#endif',a)
    s=s[:a]+'''static void usb_spk_task(void *pvParam)
{
    static uint8_t pcm[CFG_TUD_AUDIO_FUNC_1_EP_OUT_SW_BUF_SZ];
    while (1) {
        ulTaskNotifyTake(pdTRUE, portMAX_DELAY);
        while (s_uac_device->spk_active) {
            portENTER_CRITICAL(&gq_mux);
            size_t n = gq_used < sizeof(pcm) ? gq_used : sizeof(pcm);
            n -= n % 4; /* 16-bit stereo frames in this firmware */
            size_t first = n < GQ_CAP - gq_r ? n : GQ_CAP - gq_r;
            memcpy(pcm, gq + gq_r, first);
            memcpy(pcm + first, gq, n - first);
            gq_r = (gq_r + n) % GQ_CAP;
            gq_used -= n;
            portEXIT_CRITICAL(&gq_mux);
            if (!n) break;
            if (s_uac_device->user_cfg.output_cb)
                s_uac_device->user_cfg.output_cb(pcm, n, s_uac_device->user_cfg.cb_ctx);
        }
    }
}'''+s[b:]
    # Guard early interface notifications during initialization.
    rep('xTaskNotifyGive(s_uac_device->spk_task_handle);\n        TU_LOG1', 'if (s_uac_device->spk_task_handle) xTaskNotifyGive(s_uac_device->spk_task_handle);\n        TU_LOG1')
    backup=p.with_suffix('.c.original')
    if not backup.exists(): backup.write_bytes(p.read_bytes())
    p.write_text(s,encoding='utf-8')
    print('Patched:',p)

if __name__=='__main__':
    if len(sys.argv) != 2: raise SystemExit('Usage: python patch_uac.py BUILD_ROOT')
    root=Path(sys.argv[1])
    paths=[p for p in root.rglob('usb_device_uac.c') if 'espressif__usb_device_uac' in p.parts]
    if len(paths)!=1: raise SystemExit(f'Expected exactly one UAC source, found {paths}')
    patch(paths[0])
