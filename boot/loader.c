/*
 * SurfaceRT_OS - UEFI loader for Surface 2 (Tegra 4) & Surface RT (Tegra 3)
 *
 * Responsibilities, in order:
 *   1. talk to the firmware (console, GOP, SimpleFileSystem)
 *   2. read /SRTOS/BOOT.CFG, /SRTOS/DEFAULT and /SRTOS/KERNEL.ELF from the ESP
 *   3. optionally present a short boot menu (SurfaceRT_OS / Safe Mode / Windows)
 *   4. place the kernel at a page-aligned physical address and relocate it
 *   5. build srt_bootinfo, ExitBootServices(), flush caches, jump to kernel
 *
 * After ExitBootServices() no firmware code or unmapped MMIO may be touched
 * before the kernel resets the MMU cleanly.
 */
#include "efi.h"
#include "elfload.h"
#include <srtos/bootinfo.h>
#include <srtos/string.h>

#define LOADER_VERSION "srtos-loader 1.8 (3s BootApp FastBoot)"
#define DEFAULT_KERNEL_BASE 0x82000000ull

static efi_system_table *g_st;
static efi_boot_services *g_bs;
static efi_simple_text_output *g_con;
static efi_simple_text_input *g_con_in;
static efi_handle g_image_handle;
static struct srt_framebuffer g_fb;

static void flush_range_for_kernel(uintptr_t start, uintptr_t len);

static void flush_fb_line(uintptr_t start, uintptr_t len)
{
    uintptr_t p = start & ~(uintptr_t)31u;
    uintptr_t end = start + len;
    for (; p < end; p += 32u) {
        __asm__ __volatile__("mcr p15, 0, %0, c7, c10, 1" : : "r"(p)); /* DCCMVAC */
    }
    __asm__ __volatile__("dsb");
}

/* Draw a large, instant visual boot-stage progress bar at top-left of the
 * Surface logo screen (stages 1..6) using direct GOP writes (zero slow con_out). */
static void boot_progress_bar(unsigned stage, uint32_t rgb_col)
{
    uint32_t stride, x0, y0, r, c, px;
    volatile uint32_t *fb_base;
    if (!g_fb.phys || g_fb.width < 480u || g_fb.height < 48u || stage == 0 || stage > 6u) {
        return;
    }
    stride = g_fb.stride ? g_fb.stride : g_fb.width;
    x0 = 20u + (stage - 1u) * 72u;
    y0 = 16u;
    px = (g_fb.format == SRT_FB_RGBX)
         ? (((rgb_col & 0xFFu) << 16) | (rgb_col & 0xFF00u) | ((rgb_col >> 16) & 0xFFu))
         : rgb_col;
    fb_base = (volatile uint32_t *)(uintptr_t)g_fb.phys;
    for (r = 0; r < 22u; r++) {
        volatile uint32_t *row = fb_base + (size_t)(y0 + r) * stride + x0;
        for (c = 0; c < 60u; c++) {
            row[c] = px;
        }
        flush_fb_line((uintptr_t)row, 60u * sizeof(uint32_t));
    }
}

/* ------------------------------------------------------------------ output --- */
static void con_write_utf8(const char *s)
{
    uint16_t buf[256];
    size_t n = 0;
    const char *p = s;

    if (!g_con) {
        return;
    }
    while (*p) {
        unsigned char c = (unsigned char)*p++;
        uint16_t out = c;
        if (c >= 0xC0) {
            if (c >= 0xE0 && p[0] && p[1]) {
                out = (uint16_t)(((c & 0x0F) << 12) | ((p[0] & 0x3F) << 6) |
                                 (p[1] & 0x3F));
                p += 2;
            } else if (p[0]) {
                out = (uint16_t)(((c & 0x1F) << 6) | (p[0] & 0x3F));
                p += 1;
            }
        }
        if (n >= 250) {
            buf[n] = 0;
            g_con->output_string(g_con, buf);
            n = 0;
        }
        if (out == '\n') {
            buf[n++] = '\r';
        }
        buf[n++] = out;
    }
    if (n) {
        buf[n] = 0;
        g_con->output_string(g_con, buf);
    }
}

static void log_printf(const char *fmt, ...) __attribute__((format(printf, 1, 2)));
static void log_printf(const char *fmt, ...)
{
    char buf[512];
    va_list ap;
    va_start(ap, fmt);
    vsnprintf(buf, sizeof(buf), fmt, ap);
    va_end(ap);
    con_write_utf8(buf);
}

static void delay_ms(unsigned ms)
{
    if (g_bs && g_bs->stall) {
        g_bs->stall((size_t)ms * 1000u);
    }
}

static int poll_key(efi_input_key *k)
{
    efi_status st;
    if (!g_con_in || !g_con_in->read_key_stroke) {
        return 0;
    }
    st = g_con_in->read_key_stroke(g_con_in, k);
    return st == EFI_SUCCESS;
}

/* ------------------------------------------------------------------- files --- */
static efi_file *fs_root;

static int fs_volume_has_kernel(efi_file *root)
{
    uint16_t kpath[32];
    efi_file *f = 0;
    size_t i;
    static const char kname[] = "\\SRTOS\\KERNEL.ELF";
    for (i = 0; kname[i] && i + 1 < 32; i++) {
        kpath[i] = (uint16_t)(unsigned char)kname[i];
    }
    kpath[i] = 0;
    if (!root || EFI_ERROR(root->open(root, &f, kpath, EFI_OPEN_MODE_READ, 0)) || !f) {
        return 0;
    }
    f->close(f);
    return 1;
}

static int fs_mount(void)
{
    static efi_guid fs_guid = EFI_SIMPLE_FILE_SYSTEM_PROTOCOL_GUID;
    static efi_guid li_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    efi_loaded_image *li = 0;
    efi_simple_file_system *fs = 0;
    efi_status st;

    st = g_bs->handle_protocol(g_image_handle, &li_guid, (void **)&li);
    if (!EFI_ERROR(st) && li && li->device_handle) {
        st = g_bs->handle_protocol(li->device_handle, &fs_guid, (void **)&fs);
        if (!EFI_ERROR(st) && fs) {
            efi_file *cand = 0;
            if (!EFI_ERROR(fs->open_volume(fs, &cand)) && cand) {
                fs_root = cand;
                if (fs_volume_has_kernel(fs_root)) {
                    return 0;
                }
            }
        }
    }

    /* Fallback: scan all SimpleFileSystem volumes (e.g. when chainloaded from
     * Windows Boot Manager on ESP while KERNEL.ELF lives on R:\ or USB). */
    if (g_bs && g_bs->locate_handle_buffer) {
        size_t nhandles = 0, i;
        efi_handle *handles = 0;
        st = g_bs->locate_handle_buffer(2u /* ByProtocol */, &fs_guid, 0,
                                        &nhandles, &handles);
        if (!EFI_ERROR(st) && handles) {
            for (i = 0; i < nhandles; i++) {
                efi_simple_file_system *sfs = 0;
                efi_file *cand = 0;
                if (EFI_ERROR(g_bs->handle_protocol(handles[i], &fs_guid, (void **)&sfs)) || !sfs) {
                    continue;
                }
                if (EFI_ERROR(sfs->open_volume(sfs, &cand)) || !cand) {
                    continue;
                }
                if (fs_volume_has_kernel(cand)) {
                    fs_root = cand;
                    g_bs->free_pool(handles);
                    return 0;
                }
                cand->close(cand);
            }
            g_bs->free_pool(handles);
        }
    }

    if (fs_root) {
        return 0;
    }
    log_printf("loader: cannot open volume containing \\SRTOS\\KERNEL.ELF\n");
    return -1;
}

static efi_status fs_open(const uint16_t *path, efi_file **out)
{
    return fs_root->open(fs_root, out, path, EFI_OPEN_MODE_READ, 0);
}

/* Reads a whole file into pool memory (+1 NUL terminator). Returns NULL on error. */
static void *fs_read_all(const uint16_t *path, size_t *out_len)
{
    static efi_guid info_guid = EFI_FILE_INFO_GUID;
    efi_file *f = 0;
    efi_file_info *info = 0;
    size_t info_size = 0, file_len = 0, read_len = 0;
    void *buf = 0;
    efi_status st;

    st = fs_open(path, &f);
    if (EFI_ERROR(st) || !f) {
        return 0;
    }
    st = f->get_info(f, &info_guid, &info_size, 0);
    if (st != EFI_BUFFER_TOO_SMALL && EFI_ERROR(st)) {
        f->close(f);
        return 0;
    }
    if (g_bs->allocate_pool(EFI_LOADER_DATA, info_size, (void **)&info) != EFI_SUCCESS) {
        f->close(f);
        return 0;
    }
    st = f->get_info(f, &info_guid, &info_size, info);
    if (EFI_ERROR(st)) {
        g_bs->free_pool(info);
        f->close(f);
        return 0;
    }
    file_len = (size_t)info->file_size;
    g_bs->free_pool(info);
    if (!file_len || g_bs->allocate_pool(EFI_LOADER_DATA, file_len + 1u, &buf) != EFI_SUCCESS) {
        f->close(f);
        return 0;
    }
    read_len = file_len;
    st = f->read(f, &read_len, buf);
    f->close(f);
    if (EFI_ERROR(st)) {
        g_bs->free_pool(buf);
        return 0;
    }
    ((char *)buf)[read_len] = 0;
    *out_len = read_len;
    return buf;
}

static size_t utf8_to_ucs2(const char *in, uint16_t *out, size_t cap)
{
    size_t n = 0;
    while (*in && n + 1 < cap) {
        out[n++] = (uint16_t)(unsigned char)*in++;
    }
    out[n] = 0;
    return n;
}

static int fs_exists(const char *ascii_path)
{
    uint16_t u16path[80];
    efi_file *f = 0;
    utf8_to_ucs2(ascii_path, u16path, 80);
    if (EFI_ERROR(fs_open(u16path, &f)) || !f) {
        return 0;
    }
    f->close(f);
    return 1;
}

/* --------------------------------------------------------------------- GOP --- */
static int gop_setup(void)
{
    static efi_guid gop_guid = EFI_GRAPHICS_OUTPUT_PROTOCOL_GUID;
    efi_graphics_output *gop = 0;
    efi_status st;
    uint32_t i, best = 0xFFFFFFFFu;
    uint64_t best_pixels = 0;

    st = g_bs->locate_protocol(&gop_guid, 0, (void **)&gop);
    if (EFI_ERROR(st) || !gop || !gop->mode) {
        log_printf("loader: no GOP, running headless\n");
        return -1;
    }

    /* Fast path: if firmware is already in a native linear high-res mode
     * (Surface 2 = 1920x1080, Surface RT = 1366x768), skip slow query_mode loop! */
    if (gop->mode->info && gop->mode->frame_buffer_base &&
        gop->mode->info->pixel_format < 2u &&
        gop->mode->info->horizontal_resolution >= 1280u &&
        gop->mode->info->vertical_resolution >= 720u) {
        best = gop->mode->mode;
    } else {
        for (i = 0; i < gop->mode->max_mode; i++) {
            efi_gop_mode_info *mi = 0;
            size_t sz = 0;
            uint64_t px;
            if (EFI_ERROR(gop->query_mode(gop, i, &sz, &mi)) || !mi) {
                continue;
            }
            if (mi->pixel_format >= 2u) {
                continue;
            }
            if (mi->horizontal_resolution == 1920 && mi->vertical_resolution == 1080) {
                best = i;
                break;
            }
            px = (uint64_t)mi->horizontal_resolution * mi->vertical_resolution;
            if (mi->horizontal_resolution == 1366 && mi->vertical_resolution == 768) {
                best = i;
                best_pixels = px;
            } else if (px > best_pixels) {
                best = i;
                best_pixels = px;
            }
        }
    }
    if (best != 0xFFFFFFFFu && best != gop->mode->mode) {
        if (EFI_ERROR(gop->set_mode(gop, best))) {
            log_printf("loader: could not switch GOP mode, staying at %u\n",
                       (unsigned)gop->mode->mode);
        }
    }
    if (!gop->mode->info || !gop->mode->frame_buffer_base ||
        gop->mode->info->pixel_format == 3u) {
        log_printf("loader: GOP has no linear framebuffer\n");
        return -1;
    }
    g_fb.phys = gop->mode->frame_buffer_base;
    g_fb.width = gop->mode->info->horizontal_resolution;
    g_fb.height = gop->mode->info->vertical_resolution;
    g_fb.stride = gop->mode->info->pixels_per_scan_line
                      ? gop->mode->info->pixels_per_scan_line
                      : g_fb.width;
    g_fb.bpp = 32;
    g_fb.format = (gop->mode->info->pixel_format == 1u) ? SRT_FB_BGRX
                  : (gop->mode->info->pixel_format == 0u) ? SRT_FB_RGBX
                  : SRT_FB_UNKNOWN;
    return 0;
}

/* ------------------------------------------------------------------ config --- */
struct boot_cfg {
    char kernel[64];
    char platform[32];
    char cmdline[SRT_CMDLINE_MAX];
    uint64_t kernel_base;
    unsigned timeout_ms;
    int safe_mode;
};

static void cfg_defaults(struct boot_cfg *c)
{
    memset(c, 0, sizeof(*c));
    strlcpy(c->kernel, "KERNEL.ELF", sizeof(c->kernel));
    strlcpy(c->platform, "tegra114", sizeof(c->platform));
    strlcpy(c->cmdline, "console=fb,uart loglevel=info", sizeof(c->cmdline));
    c->kernel_base = DEFAULT_KERNEL_BASE;
    c->timeout_ms = 0;
    c->safe_mode = 0;
}

static void cfg_parse(struct boot_cfg *c, const char *text)
{
    const char *p = text;
    while (*p) {
        const char *eol = p;
        char line[320];
        size_t len;
        while (*eol && *eol != '\n' && *eol != '\r') {
            eol++;
        }
        len = (size_t)(eol - p);
        if (len >= sizeof(line)) {
            len = sizeof(line) - 1;
        }
        memcpy(line, p, len);
        line[len] = 0;
        p = *eol ? eol + 1 : eol;

        {
            char *s = line;
            char *eq;
            while (*s == ' ' || *s == '\t') {
                s++;
            }
            if (*s == '#' || *s == ';' || !*s) {
                continue;
            }
            eq = strchr(s, '=');
            if (!eq) {
                continue;
            }
            *eq = 0;
            {
                char *k = s;
                char *v = eq + 1;
                char *end = v + strlen(v);
                char *kend = k + strlen(k);
                while (kend > k && (kend[-1] == ' ' || kend[-1] == '\t')) {
                    *--kend = 0;
                }
                while (end > v && (end[-1] == ' ' || end[-1] == '\t')) {
                    *--end = 0;
                }
                while (*v == ' ' || *v == '\t') {
                    v++;
                }
                if (!strcasecmp(k, "kernel")) {
                    strlcpy(c->kernel, v, sizeof(c->kernel));
                } else if (!strcasecmp(k, "platform")) {
                    strlcpy(c->platform, v, sizeof(c->platform));
                } else if (!strcasecmp(k, "cmdline")) {
                    strlcpy(c->cmdline, v, sizeof(c->cmdline));
                } else if (!strcasecmp(k, "kernel_base")) {
                    c->kernel_base = strtoul(v, 0, 0);
                } else if (!strcasecmp(k, "timeout")) {
                    c->timeout_ms = (unsigned)strtoul(v, 0, 10) * 1000u;
                } else if (!strcasecmp(k, "safemode")) {
                    c->safe_mode = (int)strtoul(v, 0, 10);
                }
            }
        }
    }
}

/* --------------------------------------------------------------- allocator --- */
static int efi_alloc_pages(uintptr_t want, uintptr_t size, uintptr_t *got, void *ctx)
{
    uint64_t pages = EFI_SIZE_TO_PAGES(size);
    uint64_t addr = (uint64_t)want;
    efi_status st;
    (void)ctx;

    if (want) {
        st = g_bs->allocate_pages(EFI_ALLOCATE_ADDRESS, EFI_LOADER_DATA,
                                  (size_t)pages, &addr);
        if (!EFI_ERROR(st)) {
            *got = (uintptr_t)addr;
            return 0;
        }
        log_printf("loader: 0x%llx busy (0x%lx), allocating anywhere\n",
                   (unsigned long long)want, (unsigned long)st);
    }
    /* Fallback: over-allocate by 64 KiB and align up so relocation bias is
     * 64 KiB aligned whenever possible (zero MOVW/MOVT low-16 carry). */
    addr = 0;
    st = g_bs->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_DATA,
                              (size_t)(pages + 16u), &addr);
    if (!EFI_ERROR(st)) {
        *got = (uintptr_t)((addr + 0xFFFFull) & ~0xFFFFull);
        return 0;
    }
    addr = 0;
    st = g_bs->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_DATA,
                              (size_t)pages, &addr);
    if (EFI_ERROR(st)) {
        return -1;
    }
    *got = (uintptr_t)addr;
    return 0;
}

/* ------------------------------------------------------------- memory map ---- */
static int memmap_fill(struct srt_bootinfo *bi)
{
    size_t size = 0, map_key = 0, descsize = 0;
    uint32_t descver = 0, i;
    efi_memory_descriptor *map = 0;
    efi_status st;

    st = g_bs->get_memory_map(&size, 0, &map_key, &descsize, &descver);
    if (st != EFI_BUFFER_TOO_SMALL || !descsize) {
        return -1;
    }
    size += 4u * descsize;
    if (g_bs->allocate_pool(EFI_LOADER_DATA, size, (void **)&map) != EFI_SUCCESS) {
        return -1;
    }
    st = g_bs->get_memory_map(&size, map, &map_key, &descsize, &descver);
    if (EFI_ERROR(st)) {
        g_bs->free_pool(map);
        return -1;
    }
    bi->mem_region_capacity = SRT_MAX_MEM_REGIONS;
    bi->mem_region_count = 0;
    for (i = 0; (size_t)i < size / descsize &&
                bi->mem_region_count < (SRT_MAX_MEM_REGIONS - 5u); i++) {
        efi_memory_descriptor *d = (efi_memory_descriptor *)((char *)map +
                                                           (size_t)i * descsize);
        struct srt_mem_region *r = &bi->mem[bi->mem_region_count];
        uint32_t type;
        switch (d->type) {
        case 7:  /* conventional */
        case 1:  /* loader code */
        case 2:  /* loader data */
        case 3:  /* boot services code */
        case 4:  /* boot services data */
            type = SRT_MEM_USABLE;
            break;
        case 9:
            type = SRT_MEM_ACPI;
            break;
        case 5:
        case 6:
            type = SRT_MEM_RUNTIME;
            break;
        case 11:
        case 12:
            type = SRT_MEM_DEVICE;
            break;
        default:
            type = SRT_MEM_RESERVED;
            break;
        }
        if (!d->number_of_pages) {
            continue;
        }
        r->base = d->physical_start;
        r->size = d->number_of_pages * EFI_PAGE_SIZE;
        r->type = type;
        r->flags = 0;
        bi->mem_region_count++;
    }
    g_bs->free_pool(map);
    return 0;
}

static void memmap_add_reserved(struct srt_bootinfo *bi, uint64_t base, uint64_t size,
                                uint32_t type)
{
    if (bi->mem_region_count >= SRT_MAX_MEM_REGIONS) {
        return;
    }
    bi->mem[bi->mem_region_count].base = base;
    bi->mem[bi->mem_region_count].size = size;
    bi->mem[bi->mem_region_count].type = type;
    bi->mem[bi->mem_region_count].flags = 0;
    bi->mem_region_count++;
}

/* ---------------------------------------------------------- chainloading --- */
/*
 * Build a UEFI device path for `file` on our boot volume: take the volume's
 * DevicePath protocol from li->device_handle, copy up to (not including) the
 * 0x7F end node, append a MEDIA_FILEPATH_DP node and an End-Entire node.
 */
static void *device_path_for(const uint16_t *file)
{
    static efi_guid li_guid = EFI_LOADED_IMAGE_PROTOCOL_GUID;
    static efi_guid dp_guid = EFI_DEVICE_PATH_PROTOCOL_GUID;
    efi_loaded_image *li = 0;
    uint8_t *src = 0;
    size_t src_len = 0, name_len = 0, node_len, total, off;
    uint8_t *out = 0;
    static const uint8_t end_node[4] = { 0x7F, 0xFF, 0x04, 0x00 };

    if (EFI_ERROR(g_bs->handle_protocol(g_image_handle, &li_guid, (void **)&li)) ||
        !li || !li->device_handle) {
        return 0;
    }
    if (EFI_ERROR(g_bs->handle_protocol(li->device_handle, &dp_guid, (void **)&src)) ||
        !src) {
        return 0;
    }
    for (;;) {
        uint8_t typ = src[src_len + 0];
        uint8_t sub = src[src_len + 1];
        uint16_t len = (uint16_t)(src[src_len + 2] | (src[src_len + 3] << 8));
        if (typ == 0x7F && sub == 0xFF) {
            break; /* stop before End-Entire node */
        }
        if (len < 4 || src_len + len > 4096) {
            return 0;
        }
        src_len += len;
    }
    while (file[name_len]) {
        name_len++;
    }
    node_len = 4u + (name_len + 1u) * 2u;
    total = src_len + node_len + sizeof(end_node);
    if (g_bs->allocate_pool(EFI_LOADER_DATA, total, (void **)&out) != EFI_SUCCESS) {
        return 0;
    }
    memset(out, 0, total);
    memcpy(out, src, src_len);
    off = src_len;
    out[off + 0] = 0x04; /* MEDIA_DEVICE_PATH */
    out[off + 1] = 0x04; /* MEDIA_FILEPATH_DP */
    out[off + 2] = (uint8_t)(node_len & 0xFFu);
    out[off + 3] = (uint8_t)(node_len >> 8);
    memcpy(out + off + 4, file, (name_len + 1u) * 2u);
    off += node_len;
    memcpy(out + off, end_node, sizeof(end_node));
    return out;
}

static int chainload(const uint16_t *path)
{
    void *dp = device_path_for(path);
    efi_handle handle = 0;
    efi_status st;
    size_t exit_size = 0;
    void *exit_data = 0;

    if (!dp || !g_bs->load_image) {
        return -1;
    }
    st = g_bs->load_image(0, g_image_handle, dp, 0, 0, &handle);
    if (EFI_ERROR(st) || !handle) {
        log_printf("loader: cannot load Windows boot manager (0x%lx)\n",
                   (unsigned long)st);
        return -1;
    }
    log_printf("loader: starting Windows boot manager...\n");
    st = g_bs->start_image(handle, &exit_size, &exit_data);
    log_printf("loader: boot manager returned (0x%lx)\n", (unsigned long)st);
    return -1;
}

static int want_windows(void)
{
    uint16_t path[64];
    size_t len = 0;
    char *data;
    int result = 0;

    utf8_to_ucs2("\\SRTOS\\DEFAULT", path, 64);
    data = (char *)fs_read_all(path, &len);
    if (data) {
        if (len >= 7 && !strncasecmp(data, "windows", 7)) {
            result = 1;
        }
        g_bs->free_pool(data);
    }
    return result;
}

/* ------------------------------------------------------- cache flush & jump --- */
static void flush_range_for_kernel(uintptr_t start, uintptr_t len)
{
    uintptr_t p = start & ~(uintptr_t)31u;
    uintptr_t end = start + len;
    for (; p < end; p += 32u) {
        __asm__ __volatile__("mcr p15, 0, %0, c7, c10, 1" : : "r"(p)); /* DCCMVAC */
    }
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("mcr p15, 0, %0, c7, c5, 0" : : "r"(0)); /* ICIALLU */
    __asm__ __volatile__("dsb");
    __asm__ __volatile__("isb");
}

static int is_menu_trigger_key(const efi_input_key *k)
{
    if (k->unicode_char == '1' || k->unicode_char == '2' ||
        k->unicode_char == '3' || k->unicode_char == '\r' ||
        k->unicode_char == '\n' || k->unicode_char == ' ') {
        return 1;
    }
    /* Up/Down/Right/Left/ESC scan codes (e.g. hardware buttons / arrows). */
    if (k->scan_code == 0x01u || k->scan_code == 0x02u ||
        k->scan_code == 0x05u || k->scan_code == 0x06u ||
        k->scan_code == 0x17u) {
        return 1;
    }
    return 0;
}

static int interactive_menu(struct boot_cfg *cfg, int default_win)
{
    efi_input_key k;
    unsigned wait_ms = cfg->timeout_ms;
    unsigned elapsed = 0;
    int pressed = 0;
    int drained = 0;
    int fallback = default_win ? 3 : (cfg->safe_mode ? 2 : 1);

    /* Instant fast-boot when timeout=0: never stall in UEFI Stall()/poll_key
     * loops! Only check if a key (1/2/3/Vol-Up/Vol-Down) is already pressed. */
    if (wait_ms == 0u) {
        if (poll_key(&k)) {
            if (k.unicode_char == '2') return 2;
            if (k.unicode_char == '3' || k.unicode_char == 'w' || k.unicode_char == 'W') return 3;
        }
        return fallback;
    }

    int has_win_backup = fs_exists("\\EFI\\Microsoft\\Boot\\bootmgfw-windows.efi");
    if (has_win_backup) {
        unsigned db_wait = wait_ms ? wait_ms : 3000u;
        while (drained++ < 32 && poll_key(&k)) {
        }
        log_printf("\nDual-Boot (Internal eMMC):\n");
        log_printf("  [Vol-Up   / 1] SurfaceRT_OS (Normal)\n");
        log_printf("  [           2] SurfaceRT_OS (Safe Mode)\n");
        log_printf("  [Vol-Down / 3] Windows RT 8.1\n");
        log_printf("Auto-booting %s in %us (press key or Vol-Up/Down)...\n",
                   default_win ? "Windows RT" : "SurfaceRT_OS",
                   (unsigned)((db_wait + 999u) / 1000u));
        while (elapsed < db_wait) {
            if (poll_key(&k)) {
                if (k.unicode_char == '1' || k.unicode_char == 's' ||
                    k.unicode_char == 'S' || k.scan_code == 0x01u) {
                    log_printf("loader: selected SurfaceRT_OS (Normal)\n");
                    return 1;
                }
                if (k.unicode_char == '2') {
                    log_printf("loader: selected SurfaceRT_OS (Safe Mode)\n");
                    return 2;
                }
                if (k.unicode_char == '3' || k.unicode_char == 'w' ||
                    k.unicode_char == 'W' || k.scan_code == 0x02u) {
                    log_printf("loader: selected Windows RT 8.1\n");
                    return 3;
                }
                if (k.unicode_char == '\r' || k.unicode_char == '\n') {
                    return fallback;
                }
            }
            delay_ms(25);
            elapsed += 25;
        }
        return fallback;
    }

    /* Fast USB boot: skip UEFI Stall() completely when timeout=0. */
    if (wait_ms == 0u) {
        return fallback;
    }

    /* Drain stale buffered key events (e.g. Vol-Down held to boot USB). */
    while (drained++ < 32 && poll_key(&k)) {
    }

    while (elapsed < wait_ms) {
        if (poll_key(&k) && is_menu_trigger_key(&k)) {
            pressed = 1;
            break;
        }
        delay_ms(50);
        elapsed += 50;
    }
    if (!pressed) {
        return fallback;
    }

    log_printf("\nBoot Menu (auto-boot in 5s):\n");
    log_printf("  [1] SurfaceRT_OS (Normal)\n");
    log_printf("  [2] SurfaceRT_OS (Safe Mode - read-only eMMC, verbose log)\n");
    log_printf("  [3] Windows RT (chainload bootmgfw)\n");
    log_printf("Select 1, 2, or 3 (or Enter for default): ");
    elapsed = 0;
    while (elapsed < 5000u) {
        if (k.unicode_char == '1') {
            log_printf("1\n");
            return 1;
        }
        if (k.unicode_char == '2') {
            log_printf("2\n");
            return 2;
        }
        if (k.unicode_char == '3') {
            log_printf("3\n");
            return 3;
        }
        if (k.unicode_char == '\r' || k.unicode_char == '\n') {
            log_printf("\n");
            return fallback;
        }
        k.unicode_char = 0;
        k.scan_code = 0;
        if (!poll_key(&k)) {
            delay_ms(25);
            elapsed += 25;
        }
    }
    log_printf("(timeout, booting default)\n");
    return fallback;
}

/* ------------------------------------------------------------------- main ---- */
typedef void (*kernel_entry_fn)(struct srt_bootinfo *bi, uint32_t magic);

/* --------------------------------------------------- optional RAM blobs --- */
static void preload_file_to_pages(const char *ascii_path, uint64_t *phys_out,
                                  unsigned int *size_out)
{
    uint16_t u16path[80];
    size_t len = 0;
    void *tmp;
    uint64_t addr = 0;

    utf8_to_ucs2(ascii_path, u16path, 80);
    tmp = fs_read_all(u16path, &len);
    if (!tmp || !len) {
        if (tmp) {
            g_bs->free_pool(tmp);
        }
        return;
    }
    if (!EFI_ERROR(g_bs->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_DATA,
                                        EFI_SIZE_TO_PAGES(len), &addr))) {
        memcpy((void *)(uintptr_t)addr, tmp, len);
        *phys_out = addr;
        *size_out = (unsigned int)len;
        log_printf("loader: preloaded %s (%u bytes @ 0x%llx)\n", ascii_path,
                   (unsigned)len, (unsigned long long)addr);
    }
    g_bs->free_pool(tmp);
}

static void load_and_jump(void)
{
    struct boot_cfg cfg;
    struct elf_image img;
    struct srt_bootinfo *bi;
    void *cfg_data, *kernel_data;
    size_t cfg_len = 0, kernel_len = 0, used;
    uint16_t path[80];
    uint64_t bi_phys = 0;
    int rc, choice, default_win;

    /* Pre-allocated scratch buffer for ExitBootServices retry loop (never call
     * allocate_pool between GetMemoryMap and ExitBootServices!). */
    void *ebs_map = 0;
    size_t ebs_cap = 0;

    cfg_defaults(&cfg);

    utf8_to_ucs2("\\SRTOS\\BOOT.CFG", path, 80);
    cfg_data = fs_read_all(path, &cfg_len);
    if (cfg_data) {
        cfg_parse(&cfg, (const char *)cfg_data);
        g_bs->free_pool(cfg_data);
    }
    boot_progress_bar(3, 0x00FACC15u); /* Stage 3 (Yellow): FS + BOOT.CFG ready */

    default_win = want_windows();
    choice = interactive_menu(&cfg, default_win);
    if (choice == 2) {
        cfg.safe_mode = 1;
    }

    if (choice == 3) {
        uint16_t win_path[80];
        utf8_to_ucs2("\\EFI\\Microsoft\\Boot\\bootmgfw-windows.efi", win_path, 80);
        log_printf("loader: chainloading Windows boot manager\n");
        if (chainload(win_path) != 0) {
            utf8_to_ucs2("\\EFI\\Microsoft\\Boot\\bootmgfw.efi", win_path, 80);
            if (chainload(win_path) != 0) {
                log_printf("loader: no Windows boot manager found, booting SRTOS\n");
            }
        }
    }

    {
        char uname[96];
        snprintf(uname, sizeof(uname), "\\SRTOS\\%s", cfg.kernel);
        utf8_to_ucs2(uname, path, 80);
    }
    kernel_data = fs_read_all(path, &kernel_len);
    if (!kernel_data) {
        log_printf("loader: cannot read \\SRTOS\\%s - nothing to boot\n", cfg.kernel);
        return;
    }

    memset(&img, 0, sizeof(img));
    rc = elf_load_image(kernel_data, kernel_len, (uintptr_t)cfg.kernel_base,
                        efi_alloc_pages, 0, &img);
    g_bs->free_pool(kernel_data);
    if (rc != ELF_OK) {
        log_printf("loader: ELF load failed (%d)\n", rc);
        return;
    }
    boot_progress_bar(4, 0x00F97316u); /* Stage 4 (Orange): KERNEL.ELF read + relocated */

    if (EFI_ERROR(g_bs->allocate_pages(EFI_ALLOCATE_ANY_PAGES, EFI_LOADER_DATA,
                                       EFI_SIZE_TO_PAGES(sizeof(*bi)), &bi_phys))) {
        log_printf("loader: cannot allocate bootinfo\n");
        return;
    }
    bi = (struct srt_bootinfo *)(uintptr_t)bi_phys;
    memset(bi, 0, sizeof(*bi));
    bi->magic = SRT_BOOT_MAGIC;
    bi->abi_version = SRT_BOOT_ABI;
    bi->size = sizeof(*bi);
    bi->loader_flags = 0;
    if (g_fb.phys) {
        bi->loader_flags |= SRT_BOOT_FLAG_FB_VALID;
    }
    if (cfg.safe_mode) {
        bi->loader_flags |= SRT_BOOT_FLAG_SAFE_MODE;
    }
    bi->kernel_phys_base = img.load_base;
    bi->kernel_size = img.span;
    bi->kernel_link_base = img.link_base;
    if (!strcasecmp(cfg.platform, "tegra30")) {
        bi->cpu_clock_hz = 1300000000ull; /* Tegra 3 T30: 4x 1.3 GHz */
    } else {
        bi->cpu_clock_hz = 1800000000ull; /* Tegra 4 T114: 4x 1.8 GHz */
    }
    bi->uart_clock_hz = 0; /* Preserve firmware UART baud unless overridden */
    bi->plt_clock_hz = 408000000ull;
    bi->fb = g_fb;
    if (cfg.safe_mode) {
        snprintf(bi->cmdline, sizeof(bi->cmdline), "%s safemode=1", cfg.cmdline);
    } else {
        strlcpy(bi->cmdline, cfg.cmdline, sizeof(bi->cmdline));
    }
    strlcpy(bi->loader_version, LOADER_VERSION, sizeof(bi->loader_version));

    /* Preload Wi-Fi firmware into RAM so wlan0 always has 88W8797/SD8897
     * firmware ready immediately even when internal eMMC holds Windows ESP. */
    preload_file_to_pages("\\FIRMWARE\\88W8797.BIN", &bi->wifi_fw_phys,
                          &bi->wifi_fw_size);
    if (!bi->wifi_fw_phys) {
        preload_file_to_pages("\\FIRMWARE\\SD8897.BIN", &bi->wifi_fw_phys,
                              &bi->wifi_fw_size);
    }
    preload_file_to_pages("\\SRTOS\\WIFI.CFG", &bi->wifi_cfg_phys,
                          &bi->wifi_cfg_size);

    if (memmap_fill(bi) != 0) {
        log_printf("loader: warning: memory map unavailable\n");
    }
    {
        uint64_t ram_base = ~0ull, ram_end = 0;
        for (used = 0; used < bi->mem_region_count; used++) {
            if (bi->mem[used].type == SRT_MEM_USABLE) {
                if (bi->mem[used].base < ram_base) {
                    ram_base = bi->mem[used].base;
                }
                if (bi->mem[used].base + bi->mem[used].size > ram_end) {
                    ram_end = bi->mem[used].base + bi->mem[used].size;
                }
            }
        }
        bi->ram_base = (ram_base == ~0ull) ? 0x80000000ull : ram_base;
        bi->ram_size = (ram_end > bi->ram_base) ? ram_end - bi->ram_base : 0;
    }
    memmap_add_reserved(bi, bi->kernel_phys_base, bi->kernel_size, SRT_MEM_RESERVED);
    memmap_add_reserved(bi, bi_phys,
                        (uint64_t)EFI_SIZE_TO_PAGES(sizeof(*bi)) * EFI_PAGE_SIZE,
                        SRT_MEM_RESERVED);
    if (g_fb.phys) {
        memmap_add_reserved(bi, g_fb.phys,
                            (uint64_t)g_fb.stride * g_fb.height * 4ull,
                            SRT_MEM_FRAMEBUFFER);
    }
    if (bi->wifi_fw_phys && bi->wifi_fw_size) {
        memmap_add_reserved(bi, bi->wifi_fw_phys,
                            (uint64_t)EFI_SIZE_TO_PAGES(bi->wifi_fw_size) * EFI_PAGE_SIZE,
                            SRT_MEM_RESERVED);
    }
    if (bi->wifi_cfg_phys && bi->wifi_cfg_size) {
        memmap_add_reserved(bi, bi->wifi_cfg_phys,
                            (uint64_t)EFI_SIZE_TO_PAGES(bi->wifi_cfg_size) * EFI_PAGE_SIZE,
                            SRT_MEM_RESERVED);
    }
    /* Pre-allocate a generous memory-map buffer once before ExitBootServices. */
    ebs_cap = 32768u;
    if (g_bs->allocate_pool(EFI_LOADER_DATA, ebs_cap, &ebs_map) != EFI_SUCCESS) {
        log_printf("loader: out of memory before ExitBootServices\n");
        return;
    }

    for (used = 0; used < 6; used++) {
        efi_status st;
        size_t size = ebs_cap, map_key = 0, descsize = 0;
        uint32_t descver = 0;

        st = g_bs->get_memory_map(&size, (efi_memory_descriptor *)ebs_map,
                                  &map_key, &descsize, &descver);
        if (st == EFI_BUFFER_TOO_SMALL) {
            g_bs->free_pool(ebs_map);
            ebs_cap = size + 8u * (descsize ? descsize : 48u);
            if (g_bs->allocate_pool(EFI_LOADER_DATA, ebs_cap, &ebs_map) != EFI_SUCCESS) {
                log_printf("loader: out of memory growing memmap\n");
                return;
            }
            size = ebs_cap;
            st = g_bs->get_memory_map(&size, (efi_memory_descriptor *)ebs_map,
                                      &map_key, &descsize, &descver);
        }
        if (EFI_ERROR(st)) {
            log_printf("loader: get_memory_map failed (0x%lx)\n", (unsigned long)st);
            return;
        }
        st = g_bs->exit_boot_services(g_image_handle, map_key);
        if (!EFI_ERROR(st)) {
            g_bs = 0;
            g_con = 0;
            g_con_in = 0;
            break;
        }
    }
    if (g_bs) {
        log_printf("loader: ExitBootServices failed, aborting\n");
        return;
    }

    boot_progress_bar(5, 0x00A855F7u); /* Stage 5 (Purple): ExitBootServices OK */
    if (bi->wifi_fw_phys && bi->wifi_fw_size) {
        flush_range_for_kernel((uintptr_t)bi->wifi_fw_phys, bi->wifi_fw_size);
    }
    if (bi->wifi_cfg_phys && bi->wifi_cfg_size) {
        flush_range_for_kernel((uintptr_t)bi->wifi_cfg_phys, bi->wifi_cfg_size);
    }
    flush_range_for_kernel((uintptr_t)bi, sizeof(*bi));
    flush_range_for_kernel(img.load_base, img.span);
    boot_progress_bar(6, 0x0022C55Eu); /* Stage 6 (Green): Jumping to Kernel! */
    ((kernel_entry_fn)img.entry)(bi, SRT_BOOT_MAGIC);
    for (;;) {
    }
}

static efi_status efi_main_common(efi_handle image_handle, efi_system_table *st)
{
    g_st = st;
    g_bs = st->boot_services;
    g_con = st->con_out;
    g_con_in = st->con_in;
    g_image_handle = image_handle;

    /* Grab GOP FIRST and draw Stage 1 BEFORE set_watchdog_timer so we can
     * prove immediately whether loader entered cleanly! */
    gop_setup();
    boot_progress_bar(1, 0x003B82F6u); /* Stage 1 (Blue): efi_main + GOP ready */

    if (g_bs && g_bs->set_watchdog_timer) {
        g_bs->set_watchdog_timer(0, 0, 0, 0);
    }
    boot_progress_bar(2, 0x0006B6D4u); /* Stage 2 (Cyan): Watchdog disabled */

    if (fs_mount() != 0) {
        return EFI_LOAD_ERROR;
    }
    load_and_jump();

    log_printf("loader: stopping. press the power button to reset.\n");
    delay_ms(4000);
    return EFI_SUCCESS;
}

#ifdef SRTOS_BOOTAPP
/*
 * Restore Surface 2 UEFI ARM CP15 context saved by Microsoft bootmgfw.efi /
 * bootarm.efi inside BL_FIRMWARE_DESCRIPTOR (PBOOT_APPLICATION_PARAMETER_BLOCK
 * + FirmwareParametersOffset at +0x30):
 *   +0x08: EFI_HANDLE        ImageHandle
 *   +0x0C: EFI_SYSTEM_TABLE *SystemTable
 *   +0x10: SCTLR             (CP15 c1, c0, 0)
 *   +0x14: VBAR              (CP15 c12, c0, 0)
 *   +0x20: TPIDRPRW          (CP15 c13, c0, 4)
 *   +0x28: TTBR0 base | +0x2C: TTBR0 attr (CP15 c2, c0, 0)
 *   +0x38: InterruptState    (non-zero => re-enable IRQ/FIQ)
 */
static void restore_uefi_context_from_bootmgr(const uint8_t *fw)
{
    uint32_t irq_state = *(const uint32_t *)(fw + 0x38u);
    uint32_t ttbr0     = *(const uint32_t *)(fw + 0x28u) | *(const uint32_t *)(fw + 0x2Cu);
    uint32_t tpidrprw  = *(const uint32_t *)(fw + 0x20u);
    uint32_t sctlr     = *(const uint32_t *)(fw + 0x10u);
    uint32_t vbar      = *(const uint32_t *)(fw + 0x14u);
    uint32_t zero      = 0u;

    __asm__ __volatile__("cpsid if\n\tisb" ::: "memory");

    /* Switch TTBR0 back to UEFI identity-mapped page tables + invalidate TLB/BP */
    __asm__ __volatile__(
        "mcr p15, 0, %0, c2, c0, 0\n\t"
        "isb\n\t"
        "mcr p15, 0, %1, c8, c7, 0\n\t"
        "mcr p15, 0, %1, c7, c5, 6\n\t"
        "dsb\n\t"
        "isb\n\t"
        :: "r"(ttbr0), "r"(zero) : "memory");

    /* Restore UEFI TPIDRPRW and SCTLR + invalidate TLB/BP */
    __asm__ __volatile__(
        "mcr p15, 0, %0, c13, c0, 4\n\t"
        "isb\n\t"
        "mcr p15, 0, %1, c1, c0, 0\n\t"
        "mcr p15, 0, %2, c8, c7, 0\n\t"
        "mcr p15, 0, %2, c7, c5, 6\n\t"
        "dsb\n\t"
        "isb\n\t"
        :: "r"(tpidrprw), "r"(sctlr), "r"(zero) : "memory");

    /* Restore UEFI VBAR and clear SCTLR.V (high vectors bit 13) */
    __asm__ __volatile__(
        "mcr p15, 0, %0, c12, c0, 0\n\t"
        "mrc p15, 0, r3, c1, c0, 0\n\t"
        "bic r3, r3, #0x2000\n\t"
        "mcr p15, 0, r3, c1, c0, 0\n\t"
        "isb\n\t"
        :: "r"(vbar) : "r3", "memory");

    if (irq_state) {
        __asm__ __volatile__("cpsie if\n\tisb" ::: "memory");
    }
}

__attribute__((section(".text.efi_main")))
efi_status efi_main(void *params, void *lib_params)
{
    const uint8_t *p = (const uint8_t *)params;
    const uint8_t *fw;
    uint32_t fw_off;
    efi_handle image_handle;
    efi_system_table *st;
    (void)lib_params;

    if (!p) {
        return (efi_status)0xC000000Du; /* STATUS_INVALID_PARAMETER */
    }
    fw_off = *(const uint32_t *)(p + 0x30u);
    fw = p + fw_off;
    restore_uefi_context_from_bootmgr(fw);

    image_handle = (efi_handle)(uintptr_t)*(const uint32_t *)(fw + 0x08u);
    st = (efi_system_table *)(uintptr_t)*(const uint32_t *)(fw + 0x0Cu);
    if (!st) {
        return (efi_status)0xC000000Du;
    }
    return efi_main_common(image_handle, st);
}
#else
__attribute__((section(".text.efi_main")))
efi_status efi_main(efi_handle image_handle, efi_system_table *st)
{
    return efi_main_common(image_handle, st);
}
#endif
