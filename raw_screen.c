// Include the header file to get access to the MicroPython API
#include "py/dynruntime.h"

#define INT(v) mp_obj_get_int(v)
#define PY_INT(v) mp_obj_new_int(v)
#define INT_ARG(i) INT(args[i])
#define CALL(fun, n_args, n_kw, args) mp_call_function_n_kw(fun, n_args, n_kw, args)
#define WRITE(addr, data) writeargs[0] = PY_INT(addr);\
    writeargs[1] = PY_INT(data);\
    CALL(write, 2, 0, writeargs);
#define PAINT(x, y, plane, brush, v) paintargs[0] = PY_INT(x);\
    paintargs[1] = PY_INT(y);\
    paintargs[2] = PY_INT(plane);\
    paintargs[3] = PY_INT(brush);\
    paintargs[4] = PY_INT(v);\
    CALL(paint, 5, 0, paintargs);

// helper function
static mp_int_t in_bounds_raw(mp_int_t x, mp_int_t y, mp_int_t w, mp_int_t h) {
    return x >= 0 && x < w && y >= 0 && y < h;
}

// Checks if a x, y vector is in the bounds of a screen of size w, h
static mp_obj_t in_bounds(size_t n_args, const mp_obj_t *args) {
    int x = INT_ARG(0);
    int y = INT_ARG(1);
    int w = INT_ARG(2);
    int h = INT_ARG(3);
    return mp_obj_new_bool(in_bounds_raw(x, y, w, h));
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(in_bounds_obj, 4, 4, in_bounds);

// Clears the entire screen from a start to an end
static mp_obj_t clear(mp_obj_t buffer, mp_obj_t start, mp_obj_t end) {
    mp_buffer_info_t buf;
    mp_get_buffer_raise(buffer, &buf, MP_BUFFER_WRITE);
    uint8_t *data = (uint8_t *)buf.buf;
    for (int i = INT(start); i < INT(end); i++) data[i] = 0x00;
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_3(clear_obj, clear);

// QR0/QR8 cache: 2 banks x 4 register pairs, as used by ease.rs write_run.
typedef struct {
    uint16_t val[8];
    bool valid[8];
} qr_cache_t;

// picoease is a built-in module, so this is just a sys.modules lookup.
static mp_obj_t get_run(void) {
    mp_obj_t mod = mp_import_name(MP_QSTR_picoease, mp_const_none, mp_obj_new_int(0));
    return mp_load_attr(mod, MP_QSTR_run);
}

// Run one Casio CPU instruction (two 16-bit words) through picoease.run.
static void run2(mp_obj_t run, int w1, int w2) {
    mp_obj_t runargs[2];
    runargs[0] = mp_obj_new_int(w1);
    runargs[1] = mp_obj_new_int(w2);
    mp_call_function_n_kw(run, 2, 0, runargs);
}

// Write len bytes at addr with EA auto-increment, 8 bytes per ST QRn and
// 1-2 bytes for the unaligned head/tail. This is the proven ease.rs sequence.
static void write_run(mp_obj_t run, int addr, const uint8_t *data, int len, qr_cache_t *cache) {
    run2(run, 0xF00C, addr);
    int i = 0;
    while (i < len && ((addr + i) & 7)) {
        if (((addr + i) & 1) == 0 && i + 1 < len) {
            run2(run, data[i], 0x0100 | data[i+1]);
            cache->valid[0] = cache->valid[1] = false;
            run2(run, 0xE300, 0x9053); // ST ER0,[EA+]
            i += 2;
        } else {
            run2(run, 0x0000, data[i]);
            cache->valid[0] = cache->valid[1] = false;
            run2(run, 0xE300, 0x9051); // ST R0,[EA+]
            i += 1;
        }
    }
    while (i + 8 <= len) {
        uint16_t pairs[4];
        for (int p = 0; p < 4; p++) {
            pairs[p] = data[i+p*2] | (data[i+p*2+1] << 8);
        }
        int bank = 0, best_hits = -1, best_free = -1;
        for (int b = 0; b < 2; b++) {
            int hits = 0, freec = 0;
            for (int p = 0; p < 4; p++) {
                int s = b * 4 + p;
                if (!cache->valid[s]) freec++;
                else if (cache->val[s] == pairs[p]) hits++;
            }
            if (hits > best_hits || (hits == best_hits && freec > best_free)) {
                best_hits = hits;
                best_free = freec;
                bank = b;
            }
        }
        for (int p = 0; p < 4; p++) {
            int s = bank * 4 + p;
            if (cache->valid[s] && cache->val[s] == pairs[p]) continue;
            int reg = bank * 8 + p * 2;
            run2(run, (reg << 8) | data[i+p*2], ((reg + 1) << 8) | data[i+p*2+1]);
            cache->val[s] = pairs[p];
            cache->valid[s] = true;
        }
        run2(run, 0xE300, bank == 0 ? 0x9057 : 0x9857); // ST QR0/QR8,[EA+]
        i += 8;
    }
    while (i + 1 < len) {
        run2(run, data[i], 0x0100 | data[i+1]);
        cache->valid[0] = cache->valid[1] = false;
        run2(run, 0xE300, 0x9053); // ST ER0,[EA+]
        i += 2;
    }
    if (i < len) {
        run2(run, 0x0000, data[i]);
        cache->valid[0] = cache->valid[1] = false;
        run2(run, 0xE300, 0x9051); // ST R0,[EA+]
    }
}

// Writes one row's changed span. Small deltas stay byte-per-byte; spans of 8+
// changed bytes go through ST QRn, which is what makes full redraws fast.
static void apply_row(mp_obj_t write, mp_obj_t run, int vram,
    const uint8_t *buf, const uint8_t *oldbuf, bool oldbuf_none,
    int i0, int x0, int x1, qr_cache_t *cache) {
    int first = -1, last = -1, changed = 0;
    for (int x = x0; x <= x1; x++) {
        int i = i0 + x;
        if (oldbuf_none || oldbuf[i] != buf[i]) {
            if (first < 0) first = x;
            last = x;
            changed++;
        }
    }
    if (first < 0) return;
    if (run != mp_const_none && changed >= 8) {
        write_run(run, vram + first, buf + i0 + first, last - first + 1, cache);
        return;
    }
    for (int x = first; x <= last; x++) {
        int i = i0 + x;
        if (oldbuf_none || oldbuf[i] != buf[i]) {
            mp_obj_t writeargs[2];
            writeargs[0] = mp_obj_new_int(vram + x);
            writeargs[1] = mp_obj_new_int(buf[i]);
            mp_call_function_n_kw(write, 2, 0, writeargs);
        }
    }
    cache->valid[0] = cache->valid[1] = false;
}

// Applies the screen buffer to the calculator
static mp_obj_t apply(size_t n_args, const mp_obj_t *args) {
    mp_obj_t writeargs[2];
    mp_obj_t write              = args[0];
    int const_select            = INT_ARG(1);
    int const_buffer            = INT_ARG(2);
    int const_width_b           = INT_ARG(3);
    int const_true_width_b      = INT_ARG(4);
    int const_height            = INT_ARG(5);
    int const_header            = INT_ARG(6);
    mp_obj_t buffer             = args[7];
    mp_obj_t oldbuffer          = args[8];
    int plane                   = INT_ARG(9);
    int start_x                 = INT_ARG(10);
    int start_y                 = INT_ARG(11);
    int end_x                   = INT_ARG(12);
    int end_y                   = INT_ARG(13);
    mp_obj_t run                = n_args > 14 ? args[14] : get_run();
    bool oldbuf_none            = oldbuffer == mp_const_none;
    mp_buffer_info_t bufinfo;
    mp_buffer_info_t oldbufinfo;
    uint8_t *buf;
    uint8_t *oldbuf;
    mp_get_buffer_raise(buffer, &bufinfo, MP_BUFFER_RW);
    buf = (uint8_t *)bufinfo.buf;
    if (!oldbuf_none) {
        mp_get_buffer_raise(oldbuffer, &oldbufinfo, MP_BUFFER_READ);
        oldbuf = (uint8_t *)oldbufinfo.buf;
    }
    if (start_x < 0) start_x = 0;
    if (start_y < 0) start_y = 0;
    if (end_x > const_width_b - 1) end_x = const_width_b - 1;
    if (end_y > const_height - 1) end_y = const_height - 1;
    qr_cache_t cache;
    for (int i = 0; i < 8; i++) {
        cache.val[i] = 0;
        cache.valid[i] = false;
    }

    WRITE(const_select, plane);
    for (int y = 0; y < const_header; y++) {
        apply_row(write, run, const_buffer + y * const_true_width_b,
            buf, oldbuf, oldbuf_none,
            (const_height + y) * const_width_b, 0, const_width_b - 1, &cache);
    }
    for (int y = start_y; y <= end_y; y++) {
        apply_row(write, run, const_buffer + (y+1) * const_true_width_b,
            buf, oldbuf, oldbuf_none,
            y * const_width_b, start_x, end_x, &cache);
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(apply_obj, 14, 15, apply);

static mp_obj_t image(size_t n_args, const mp_obj_t *args) {
    mp_obj_t paintargs[5];
    int x               = INT_ARG(0);
    int y               = INT_ARG(1);
    int w               = INT_ARG(2);
    int h               = INT_ARG(3);
    int v               = INT_ARG(4);
    int const_bright    = INT_ARG(5);
    int const_dark      = INT_ARG(6);
    int const_width     = INT_ARG(7);
    int const_height    = INT_ARG(8);
    mp_obj_t paint      = args[9];
    mp_obj_t image      = args[10];
    mp_buffer_info_t imageinfo;
    mp_get_buffer_raise(image, &imageinfo, MP_BUFFER_READ);
    uint8_t *img = (uint8_t *)imageinfo.buf;
    bool draw = false;
    // start of previous x byte
    // int xb = x / 8; // unused
    // actual row size in bytes
    int wb = ((w+7)&~7)/8;
    for (int py = 0; py < h; py++) {
        if (!draw) draw = in_bounds_raw(0, y+py, const_width, const_height);
        if (draw) {
            if (!in_bounds_raw(0, y+py, const_width, const_height)) return mp_const_none;
            for (int bx = 0; bx < wb; bx++) {
                // x offset from last byte
                int ox = x % 8;
                // current byte's address in image data
                int r = py * wb + bx;
                // previous, current and next bytes in row
                int prevb = (bx == 0) ? 0x00 : img[r-1];
                int currb = img[r];
                int nextb = (bx == wb-1) ? 0x00 : img[r+1];
                // generate brush by merging all 3 bytes next to each other
                int brush = (prevb << 16) | (currb << 8) | nextb;
                // get the byte that gets drawn to the screen
                // by offsetting the brush by the x offset
                int byte = brush >> (8 + ox);
                // draw the byte on the screen if it contains data
                if (byte) {
                    PAINT(x + bx * 8, y + py, 0, byte, v & const_bright);
                    PAINT(x + bx * 8, y + py, 1, byte, v & const_dark);
                }
                // draw the remaining part if it's being cut off by the byte border
                byte = brush >> ox;
                if (byte) {
                    PAINT(x + (bx+1) * 8, y + py, 0, byte, v & const_bright);
                    PAINT(x + (bx+1) * 8, y + py, 1, byte, v & const_dark);
                }
            }
        }
    }
    return mp_const_none;
}
static MP_DEFINE_CONST_FUN_OBJ_VAR_BETWEEN(image_obj, 11, 11, image);

// This is the entry point and is called when the module is imported
mp_obj_t mpy_init(mp_obj_fun_bc_t *self, size_t n_args, size_t n_kw, mp_obj_t *args) {
    // This must be first, it sets up the globals dict and other things
    MP_DYNRUNTIME_INIT_ENTRY

    // Make the functions available in the module's namespace
    mp_store_global(MP_QSTR_in_bounds   , MP_OBJ_FROM_PTR(&in_bounds_obj));
    mp_store_global(MP_QSTR_clear       , MP_OBJ_FROM_PTR(&clear_obj    ));
    mp_store_global(MP_QSTR_apply       , MP_OBJ_FROM_PTR(&apply_obj    ));
    mp_store_global(MP_QSTR_image       , MP_OBJ_FROM_PTR(&image_obj    ));

    // This must be last, it restores the globals dict
    MP_DYNRUNTIME_INIT_EXIT
}