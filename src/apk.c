/* ZIP access and just enough binary-XML parsing to read a package name. */
#include "aif.h"
#include "third_party/miniz.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/stat.h>

static int cmp(const void *x, const void *y) {
    return strcasecmp(((const App *)x)->name, ((const App *)y)->name);
}

int apps_load(const char *zip, Apps *a) {
    mz_zip_archive z = {0};
    a->v = NULL; a->n = 0;
    if (!mz_zip_reader_init_file(&z, zip, 0)) return -1;
    int n = mz_zip_reader_get_num_files(&z);
    a->v = calloc(n + 1, sizeof(App));
    for (int i = 0; i < n; i++) {
        mz_zip_archive_file_stat st;
        if (!mz_zip_reader_file_stat(&z, i, &st) || st.m_is_directory) continue;
        const char *f = st.m_filename;
        size_t l = strlen(f);
        if (strncasecmp(f, "apk/", 4) || l < 9 || strcasecmp(f + l - 4, ".apk")) continue;
        const char *b = strrchr(f, '/') + 1;
        if (b[0] == '.') continue;                 /* macOS "._x.apk" junk */
        App *p = &a->v[a->n++];
        p->name = strdup(b); p->index = i; p->size = st.m_uncomp_size;
        for (char *c = p->name; *c; c++) if ((unsigned char)*c < 32) *c = '_';
    }
    qsort(a->v, a->n, sizeof(App), cmp);
    mz_zip_reader_end(&z);
    return 0;
}

int cmd_extract(const char *zip, int index, const char *dest) {
    mz_zip_archive z = {0};
    if (!mz_zip_reader_init_file(&z, zip, 0)) return 1;
    int ok = mz_zip_reader_extract_to_file(&z, index, dest, 0);
    if (!ok) { fprintf(stderr, "%s\n", mz_zip_get_error_string(mz_zip_get_last_error(&z))); remove(dest); }
    mz_zip_reader_end(&z);
    return !ok;
}

static uint32_t u32(const uint8_t *p) { return p[0] | p[1] << 8 | p[2] << 16 | (uint32_t)p[3] << 24; }
static uint32_t u16(const uint8_t *p) { return p[0] | p[1] << 8; }

/* Copies string number i of a string pool as ASCII; 0 on success. */
static int pool_str(const uint8_t *d, size_t n, size_t pool, uint32_t i, char *out, size_t cap) {
    if (pool + 28 > n) return -1;
    uint32_t count = u32(d + pool + 8), flags = u32(d + pool + 16), start = u32(d + pool + 20);
    if (i >= count || pool + 28 + 4ull * i + 4 > n) return -1;
    size_t p = pool + (size_t)start + u32(d + pool + 28 + 4 * i), len, k = 0;
    if (p + 4 > n) return -1;
    int utf8 = flags & 0x100;
    if (utf8) {
        p += d[p] & 0x80 ? 2 : 1;
        if (p + 2 > n) return -1;
        len = d[p]; p++;
        if (len & 0x80) { len = (len & 0x7f) << 8 | d[p]; p++; }
    } else {
        len = u16(d + p); p += 2;
        if (len & 0x8000) return -1;
    }
    if (len + 1 > cap || p + len * (utf8 ? 1 : 2) > n) return -1;
    for (; k < len; k++) out[k] = utf8 ? d[p + k] : (u16(d + p + 2 * k) < 128 ? d[p + 2 * k] : '?');
    out[k] = 0;
    return 0;
}

/* Prints the package name; fails for anything that is not a base APK. */
int cmd_pkg(const char *apk) {
    mz_zip_archive z = {0};
    if (!mz_zip_reader_init_file(&z, apk, 0)) return 1;
    size_t n = 0;
    uint8_t *d = mz_zip_reader_extract_file_to_heap(&z, "AndroidManifest.xml", &n, 0);
    mz_zip_reader_end(&z);
    if (!d) return 1;
    size_t p = 8, pool = 0;
    char key[64], val[256] = "", split[256] = "";
    while (p + 8 <= n) {
        uint32_t type = u16(d + p), size = u32(d + p + 4);
        if (size < 8 || size > n - p) break;
        if (type == 0x0001 && !pool) pool = p;
        if (type == 0x0102 && pool && p + 36 <= n) {       /* first element: <manifest> */
            uint32_t off = u16(d + p + 24), sz = u16(d + p + 26), cnt = u16(d + p + 28);
            for (uint32_t i = 0; i < cnt; i++) {
                size_t a = p + 16 + off + (size_t)i * sz;
                if (a + 20 > n) break;
                if (pool_str(d, n, pool, u32(d + a + 4), key, sizeof key)) continue;
                if (!strcmp(key, "package")) pool_str(d, n, pool, u32(d + a + 8), val, sizeof val);
                if (!strcmp(key, "split")) pool_str(d, n, pool, u32(d + a + 8), split, sizeof split);
            }
            break;
        }
        p += size;
    }
    free(d);
    if (split[0] || !val[0] || !strchr(val, '.')) return 1;
    for (char *c = val; *c; c++)
        if (!((*c >= 'a' && *c <= 'z') || (*c >= 'A' && *c <= 'Z') || (*c >= '0' && *c <= '9') || *c == '.' || *c == '_')) return 1;
    puts(val);
    return 0;
}

/* System apps do not get native libraries unpacked by Android, so do it here. */
int cmd_libs(const char *apk, const char *abis, const char *dest) {
    mz_zip_archive z = {0};
    if (!mz_zip_reader_init_file(&z, apk, 0)) return 1;
    int n = mz_zip_reader_get_num_files(&z), any = 0, rc = 0;
    char list[256], pre[96], dir[1024], out[1400];
    snprintf(list, sizeof list, "%s", abis);
    mz_zip_archive_file_stat st;
    for (int i = 0; i < n; i++)
        if (mz_zip_reader_file_stat(&z, i, &st) && !strncmp(st.m_filename, "lib/", 4) && strstr(st.m_filename, ".so")) any = 1;
    if (!any) { mz_zip_reader_end(&z); return 0; }
    rc = 2;                                                /* has libraries, none for this CPU */
    for (char *s, *abi = strtok_r(list, ",", &s); abi && rc == 2; abi = strtok_r(NULL, ",", &s)) {
        const char *isa = !strcmp(abi, "arm64-v8a") ? "arm64" : !strncmp(abi, "armeabi", 7) ? "arm" : abi;
        snprintf(pre, sizeof pre, "lib/%s/", abi);
        size_t pl = strlen(pre);
        for (int i = 0; i < n; i++) {
            if (!mz_zip_reader_file_stat(&z, i, &st) || strncmp(st.m_filename, pre, pl)) continue;
            const char *b = st.m_filename + pl;
            size_t l = strlen(b);
            if (strchr(b, '/') || l < 4 || strcmp(b + l - 3, ".so")) continue;
            if (rc == 2) {
                snprintf(dir, sizeof dir, "%s/lib", dest); mkdir(dir, 0755);
                snprintf(dir, sizeof dir, "%s/lib/%s", dest, isa); mkdir(dir, 0755);
                rc = 0;
            }
            snprintf(out, sizeof out, "%s/%s", dir, b);
            if (!mz_zip_reader_extract_to_file(&z, i, out, 0)) { rc = 1; break; }
        }
    }
    mz_zip_reader_end(&z);
    return rc;
}
