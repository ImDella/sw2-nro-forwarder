#include "embedded_loader.h"
#include "lz4_min.h"
#include "nro_scan.h"
#include "nsp_core.h"
#include "sha256.h"

#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static void to_hex(const uint8_t *in, size_t n, char *out) {
    static const char hex[] = "0123456789abcdef";
    for (size_t i = 0; i < n; i++) {
        out[i * 2u] = hex[(in[i] >> 4) & 0x0Fu];
        out[i * 2u + 1u] = hex[in[i] & 0x0Fu];
    }
    out[n * 2u] = '\0';
}

static void test_sha256_vectors(void) {
    uint8_t digest[32];
    char hex[65];

    sha256_oneshot("", 0u, digest);
    to_hex(digest, 32u, hex);
    assert(strcmp(hex, "e3b0c44298fc1c149afbf4c8996fb92427ae41e4649b934ca495991b7852b855") == 0);

    sha256_oneshot("abc", 3u, digest);
    to_hex(digest, 32u, hex);
    assert(strcmp(hex, "ba7816bf8f01cfea414140de5dae2223b00361a396177a9cb410ff61f20015ad") == 0);

    const char *long_vec = "abcdbcdecdefdefgefghfghighijhijkijkljklmklmnlmnomnopnopq";
    Sha256Ctx ctx;
    sha256_init(&ctx);
    sha256_update(&ctx, long_vec, 17u);
    sha256_update(&ctx, long_vec + 17u, strlen(long_vec) - 17u);
    sha256_final(&ctx, digest);
    to_hex(digest, 32u, hex);
    assert(strcmp(hex, "248d6a61d20638b8e5c026930c3e6039a33ce45964ff2167f6ecedd419db06c1") == 0);
    printf("[PASS] test_sha256_vectors\n");
}

static void test_lz4_decompression(void) {
    /* Literal 'A' (1 byte), match offset 1, match_len 4 + 4 = 8 => "AAAAAAAAA" (9 bytes) */
    const uint8_t comp[4] = {0x14u, 'A', 0x01u, 0x00u};
    uint8_t out[16];
    char err[128];
    assert(lz4_decompress_block(comp, sizeof(comp), out, 9u, err, sizeof(err)));
    assert(memcmp(out, "AAAAAAAAA", 9u) == 0);

    /* Truncated stream must fail cleanly */
    assert(!lz4_decompress_block(comp, 3u, out, 9u, err, sizeof(err)));
    printf("[PASS] test_lz4_decompression\n");
}

static void test_paths_and_title_ids(void) {
    char norm[NSP_FWD_PATH_CAP];
    char err[256];

    assert(nsp_normalize_sd_nro_path("  SD:\\switch\\sphaira\\sphaira.nro ", norm, sizeof(norm), err, sizeof(err)));
    assert(strcmp(norm, "sdmc:/switch/sphaira/sphaira.nro") == 0);

    assert(nsp_normalize_sd_nro_path("sd:hbmenu.nro", norm, sizeof(norm), err, sizeof(err)));
    assert(strcmp(norm, "sdmc:/hbmenu.nro") == 0);

    assert(!nsp_normalize_sd_nro_path("sdmc:/bad\x01name.nro", norm, sizeof(norm), err, sizeof(err)));
    assert(!nsp_normalize_sd_nro_path("sdmc:/", norm, sizeof(norm), err, sizeof(err)));

    uint64_t tid = 0;
    assert(nsp_parse_title_id("0x0400f12345678000", &tid, err, sizeof(err)));
    assert(tid == 0x0400F12345678000ULL);
    assert(!nsp_parse_title_id("0100000000001000", &tid, err, sizeof(err)));
    assert(!nsp_parse_title_id("0400000000001001", &tid, err, sizeof(err)));
    assert(!nsp_parse_title_id("0400000000000000", &tid, err, sizeof(err)));
    assert(!nsp_parse_title_id("0400000000001000", &tid, err, sizeof(err)));

    NspNpdmInfo fake_donor;
    memset(&fake_donor, 0, sizeof(fake_donor));
    fake_donor.host_pid = 0x0400F00000000000ULL;
    fake_donor.pid_min = 0x0400F00000000000ULL;
    fake_donor.pid_max = 0x0400F00000001000ULL;
    char hex_tid[32];
    for (int i = 0; i < 10; i++) {
        uint64_t rtid = 0;
        assert(nsp_random_title_id(&fake_donor, NULL, NULL, &rtid, hex_tid, sizeof(hex_tid), err, sizeof(err)));
        assert(rtid == 0x0400F00000001000ULL);
    }
    printf("[PASS] test_paths_and_title_ids\n");
}

static void test_nso_rejection_and_loader(void) {
    char err[256];
    NspNsoInfo info;
    assert(nsp_inspect_nso(EMBEDDED_LOADER_MAIN, EMBEDDED_LOADER_MAIN_size, &info, err, sizeof(err)));
    assert(info.mode == NSO_MODE_UNIVERSAL);

    /* Minimal valid NSO0 that has NO SW2FWD01 and NO sdmc:/hbmenu.nro */
    uint8_t dummy_nso[0x140];
    memset(dummy_nso, 0, sizeof(dummy_nso));
    memcpy(dummy_nso, "NSO0", 4u);
    /* .text at 0x100 len 0x20 */
    dummy_nso[0x10] = 0x00u; dummy_nso[0x11] = 0x01u;
    dummy_nso[0x18] = 0x20u;
    dummy_nso[0x60] = 0x20u;
    assert(nsp_inspect_nso(dummy_nso, sizeof(dummy_nso), &info, err, sizeof(err)));
    assert(info.mode == NSO_MODE_UNSUPPORTED);

    uint8_t *patched = NULL;
    size_t patched_len = 0;
    assert(!nsp_patch_nso_forwarder(
        dummy_nso, sizeof(dummy_nso), "/hbmenu.nro", "", false, &patched, &patched_len, err, sizeof(err)));
    assert(patched == NULL);
    printf("[PASS] test_nso_rejection_and_loader\n");
}

static void test_scan_and_build_four_nsps(const char *test_dir) {
    char err[512];
    char sd_root[512];
    snprintf(sd_root, sizeof(sd_root), "%s/sd", test_dir);

    /* Verify SeedSwap folder detection & directory creation */
    char ssp_dir[512];
    nro_detect_seedswap_nsp_dir(sd_root, ssp_dir, sizeof(ssp_dir));
    assert(strstr(ssp_dir, "seedswap/nsp") != NULL);
    char out_dir[512];
    snprintf(out_dir, sizeof(out_dir), "%s/out", test_dir);
    assert(nro_mkdir_p(out_dir));

    /* Find donor main.npdm & SeedSwap hosts filtering (RSA-3072 only, Switch 1 skipped) */
    char donor_path[512];
    NspNpdmInfo donor_info;
    assert(nro_find_default_donor(sd_root, NULL, donor_path, sizeof(donor_path), &donor_info));

    NroDonorEntry donors[16];
    size_t donor_n = nro_scan_donor_candidates(sd_root, NULL, donors, 16u);
    assert(donor_n == 2u);
    bool saw_zelda = false;
    for (size_t i = 0; i < donor_n; i++) {
        assert((donors[i].info.host_pid >> 56) == 0x04ULL);
        if (strcmp(donors[i].label, "Zelda Ocarina SW2") == 0) {
            saw_zelda = true;
            assert(donors[i].info.host_pid == 0x0400999988880000ULL);
        }
    }
    assert(saw_zelda);

    char stock_loader[512];
    assert(nro_detect_stock_loader(sd_root, stock_loader, sizeof(stock_loader)));
    printf("[PASS] SeedSwap host discovery + stock loader detection\n");

    /* Scan synthetic SD card */
    NroAppList apps;
    memset(&apps, 0, sizeof(apps));
    assert(nro_scan_apps(sd_root, NULL, &apps));
    assert(apps.count == 4u);
    /* /hbmenu.nro must be pinned first */
    assert(strcmp(apps.items[0].sd_path, "sdmc:/hbmenu.nro") == 0);

    struct {
        const char *sd_match;
        const char *out_name;
        const char *override_name;
        bool no_user_select;
        bool return_to_menu;
    } cases[4] = {
        {"sdmc:/hbmenu.nro", "hbmenu_sw2.nsp", NULL, false, false},
        {"sdmc:/switch/Checkpoint/Checkpoint.nro", "checkpoint_sw2.nsp", "Checkpoint SW2", true, true},
        {"sdmc:/switch/noicon/app.nro", "noicon_sw2.nsp", NULL, false, false},
        {"sdmc:/switch/resize/app.nro", "resize_sw2.nsp", NULL, true, false}
    };

    for (size_t c = 0; c < 4u; c++) {
        const NroAppEntry *app = NULL;
        for (size_t i = 0; i < apps.count; i++) {
            if (strcmp(apps.items[i].sd_path, cases[c].sd_match) == 0) {
                app = &apps.items[i];
                break;
            }
        }
        assert(app != NULL);

        NspNroMeta meta;
        uint8_t *icon_raw = NULL;
        size_t icon_raw_len = 0u;
        assert(nsp_parse_nro_file(
            app->fs_path, app->display_path, &meta, &icon_raw, &icon_raw_len, err, sizeof(err)));

        char tid_hex[32];
        assert(nsp_random_title_id(&donor_info, NULL, NULL, NULL, tid_hex, sizeof(tid_hex), err, sizeof(err)));

        char out_nsp[768];
        snprintf(out_nsp, sizeof(out_nsp), "%s/%s", out_dir, cases[c].out_name);

        NspBuildConfig cfg;
        memset(&cfg, 0, sizeof(cfg));
        cfg.loader_bytes = EMBEDDED_LOADER_MAIN;
        cfg.loader_size = EMBEDDED_LOADER_MAIN_size;
        cfg.npdm_path = donor_path;
        cfg.out_path = out_nsp;
        cfg.name = cases[c].override_name ? cases[c].override_name : meta.name;
        cfg.author = meta.author;
        cfg.version = meta.version;
        cfg.title_id_hex = tid_hex;
        cfg.icon_bytes = icon_raw;
        cfg.icon_size = icon_raw_len;
        cfg.nro_path = app->sd_path;
        cfg.nro_argv = "";
        cfg.return_to_menu = cases[c].return_to_menu;
        cfg.no_user_select = cases[c].no_user_select;
        cfg.verify = true;

        size_t written = 0;
        if (!nsp_build_to_file(&cfg, &written, err, sizeof(err))) {
            fprintf(stderr, "Build failed for %s: %s\n", cases[c].out_name, err);
            abort();
        }
        assert(written > 0u);
        free(icon_raw);
        printf("[PASS] Built %s (%zu B, tid=%s)\n", cases[c].out_name, written, tid_hex);
    }

    nro_app_list_free(&apps);
}

static void test_nacp_trim_and_icon_reencode(void) {
    char err[256];
    uint8_t *nacp = NULL;
    size_t nacp_len = 0u;

    assert(!nsp_build_nacp(0x0400F00000000000ULL, "   ", "Dev", "1.0.0", false, &nacp, &nacp_len, err, sizeof(err)));
    assert(nacp == NULL);
    assert(!nsp_build_nacp(0x0400F00000000000ULL, "App", "\t \r\n", "1.0.0", false, &nacp, &nacp_len, err, sizeof(err)));
    assert(nacp == NULL);
    assert(!nsp_build_nacp(0x0400F00000000000ULL, "App", "Dev", "   ", false, &nacp, &nacp_len, err, sizeof(err)));
    assert(nacp == NULL);

    assert(nsp_build_nacp(0x0400F00000000000ULL, "  CleanApp  ", "\tCleanDev\n", " 1.2 ", false, &nacp, &nacp_len, err, sizeof(err)));
    assert(nacp != NULL && nacp_len == 0x4000u);
    assert(strcmp((const char *)nacp, "CleanApp") == 0);
    assert(strcmp((const char *)(nacp + 0x200u), "CleanDev") == 0);
    assert(strcmp((const char *)(nacp + 0x3060u), "1.2") == 0);
    free(nacp);
    nacp = NULL;

    uint8_t *base_jpg = NULL;
    size_t base_len = 0u;
    assert(nsp_prepare_icon_jpeg(NULL, 0u, &base_jpg, &base_len, err, sizeof(err)));
    assert(base_jpg != NULL && base_len > 4u);

    /* Inject dummy APP1/Exif segment right after SOI (FF D8) */
    static const uint8_t app1[12] = {0xFFu, 0xE1u, 0x00u, 0x0Au, 'E', 'x', 'i', 'f', 0u, 0u, 0u, 0u};
    size_t dirty_len = base_len + sizeof(app1);
    uint8_t *dirty_jpg = (uint8_t *)malloc(dirty_len);
    assert(dirty_jpg != NULL);
    dirty_jpg[0] = 0xFFu;
    dirty_jpg[1] = 0xD8u;
    memcpy(dirty_jpg + 2u, app1, sizeof(app1));
    memcpy(dirty_jpg + 2u + sizeof(app1), base_jpg + 2u, base_len - 2u);

    int w = 0, h = 0;
    assert(nsp_validate_baseline_jpeg(dirty_jpg, dirty_len, &w, &h, err, sizeof(err)));
    assert(w == 256 && h == 256);

    uint8_t *reenc_jpg = NULL;
    size_t reenc_len = 0u;
    assert(nsp_prepare_icon_jpeg(dirty_jpg, dirty_len, &reenc_jpg, &reenc_len, err, sizeof(err)));
    assert(reenc_jpg != NULL && reenc_len >= 4u);
    assert(reenc_jpg[0] == 0xFFu && reenc_jpg[1] == 0xD8u && reenc_jpg[2] == 0xFFu && reenc_jpg[3] == 0xE0u);

    size_t pos = 2u;
    bool saw_app1 = false;
    while (pos < reenc_len) {
        assert(reenc_jpg[pos] == 0xFFu);
        while (pos < reenc_len && reenc_jpg[pos] == 0xFFu) {
            pos++;
        }
        assert(pos < reenc_len);
        uint8_t marker = reenc_jpg[pos++];
        if (marker == 0xE1u) {
            saw_app1 = true;
        }
        if (marker == 0xDAu || marker == 0xD9u) {
            break;
        }
        if (marker == 0x00u || marker == 0x01u || (marker >= 0xD0u && marker <= 0xD7u)) {
            continue;
        }
        assert(pos + 2u <= reenc_len);
        uint16_t seg_len = (uint16_t)(((uint16_t)reenc_jpg[pos] << 8) | reenc_jpg[pos + 1u]);
        assert(seg_len >= 2u && pos + seg_len <= reenc_len);
        pos += seg_len;
    }
    assert(!saw_app1);

    w = 0;
    h = 0;
    assert(nsp_validate_baseline_jpeg(reenc_jpg, reenc_len, &w, &h, err, sizeof(err)));
    assert(w == 256 && h == 256);

    free(reenc_jpg);
    free(dirty_jpg);
    free(base_jpg);
    printf("[PASS] test_nacp_trim_and_icon_reencode\n");
}

int main(int argc, char **argv) {
    assert(argc >= 2);
    test_sha256_vectors();
    test_lz4_decompression();
    test_paths_and_title_ids();
    test_nso_rejection_and_loader();
    test_scan_and_build_four_nsps(argv[1]);
    test_nacp_trim_and_icon_reencode();
    printf("ALL C CORE TESTS PASSED.\n");
    return 0;
}
