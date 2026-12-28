// SPDX-License-Identifier: BSD-2-Clause-Patent
// OPPO Pad Mini (OPD2515): Read-only BSD VFS firmware reader for large firmware blobs staged
// on the macOS Data volume (e.g. /private/var/ngpu/firmware/vpu40_1v.mbn), avoiding kernel
// __DATA_CONST bloat.
#include <sys/errno.h>
#include <sys/fcntl.h>
#include <sys/vnode.h>
#include <sys/uio.h>
#include <kern/kalloc.h>
#include <stdint.h>
#include <stddef.h>
#include <string.h>

extern int opd2515_fw_read_part_file(const char *part_name, const char *path,
                                     uint8_t **out_buf, uint32_t *out_size);
extern void opd2515_fw_free_buf(uint8_t *buf, uint32_t size);

struct opd2515_vfs_fw {
    vnode_t vp;
    uint64_t size;
    uint8_t *mem_buf;
    uint32_t mem_size;
};

__attribute__((noinline))
static int try_open_esp_fallback(const char *path, struct opd2515_vfs_fw *fw)
{
    static const char *const kPrefixes[] = {
        "/Users/macos/Library/Firmware/",
        "/private/var/ngpu/firmware/",
    };
    static const char kEspDir[] = "EFI/UniXNU/Firmware/";
    const char *base = NULL;
    for (size_t i = 0; i < sizeof(kPrefixes) / sizeof(kPrefixes[0]); ++i) {
        size_t plen = strlen(kPrefixes[i]);
        if (strncmp(path, kPrefixes[i], plen) == 0 && path[plen] != '\0') {
            base = path + plen;
            break;
        }
    }
    if (!base) return ENOENT;
    size_t dlen = sizeof(kEspDir) - 1u;
    size_t blen = strlen(base);
    char esp_path[128];
    if (dlen + blen + 1u > sizeof(esp_path)) return ENAMETOOLONG;
    memcpy(esp_path, kEspDir, dlen);
    memcpy(esp_path + dlen, base, blen + 1u);

    uint8_t *buf = NULL;
    uint32_t sz = 0;
    int rc = opd2515_fw_read_part_file("unixnu_esp", esp_path, &buf, &sz);
    if (rc != 0 || !buf || sz == 0) {
        if (buf) opd2515_fw_free_buf(buf, sz);
        return rc ? rc : ENOENT;
    }
    fw->mem_buf = buf;
    fw->mem_size = sz;
    fw->size = sz;
    return 0;
}

int opd2515_vfs_fw_open(const char *path, void **handle, uint64_t *size)
{
    if (!path || !handle || !size) return EINVAL;
    struct opd2515_vfs_fw *fw = kalloc_type(struct opd2515_vfs_fw, Z_WAITOK | Z_ZERO);
    if (!fw) return ENOMEM;

    vfs_context_t ctx = vfs_context_kernel();
    int err = vnode_open(path, FREAD, 0, 0, &fw->vp, ctx);
    if (err) {
        fw->vp = NULL;
        if (try_open_esp_fallback(path, fw) == 0) {
            *handle = fw;
            *size = fw->size;
            return 0;
        }
        kfree_type(struct opd2515_vfs_fw, fw);
        return err;
    }

    struct vnode_attr va;
    VATTR_INIT(&va);
    VATTR_WANTED(&va, va_data_size);
    err = vnode_getattr(fw->vp, &va, ctx);
    if (err || !VATTR_IS_SUPPORTED(&va, va_data_size) || va.va_data_size == 0) {
        vnode_close(fw->vp, FREAD, ctx);
        fw->vp = NULL;
        if (try_open_esp_fallback(path, fw) == 0) {
            *handle = fw;
            *size = fw->size;
            return 0;
        }
        kfree_type(struct opd2515_vfs_fw, fw);
        return err ? err : EFTYPE;
    }

    fw->size = va.va_data_size;
    *handle = fw;
    *size = fw->size;
    return 0;
}

int opd2515_vfs_fw_read(void *handle, uint64_t offset, void *to, size_t length)
{
    struct opd2515_vfs_fw *fw = (struct opd2515_vfs_fw *)handle;
    if (!fw || (!fw->vp && !fw->mem_buf) || (!to && length)) return EINVAL;
    if (fw->mem_buf) {
        if (offset > fw->mem_size || length > (size_t)fw->mem_size - (size_t)offset) return EIO;
        if (length) memcpy(to, fw->mem_buf + offset, length);
        return 0;
    }
    vfs_context_t ctx = vfs_context_kernel();
    uint8_t *out = (uint8_t *)to;
    while (length) {
        const int want = (length > (1u << 24)) ? (1 << 24) : (int)length;
        int resid = want;
        int err = vn_rdwr(UIO_READ, fw->vp, (caddr_t)out, want, (off_t)offset,
                          UIO_SYSSPACE, IO_NOAUTH, vfs_context_ucred(ctx),
                          &resid, vfs_context_proc(ctx));
        if (err) return err;
        if (resid == want) return EIO;
        const size_t got = (size_t)(want - resid);
        out += got;
        offset += got;
        length -= got;
    }
    return 0;
}

void opd2515_vfs_fw_close(void *handle)
{
    struct opd2515_vfs_fw *fw = (struct opd2515_vfs_fw *)handle;
    if (!fw) return;
    if (fw->vp) {
        vnode_close(fw->vp, FREAD, vfs_context_kernel());
    }
    if (fw->mem_buf) {
        opd2515_fw_free_buf(fw->mem_buf, fw->mem_size);
    }
    kfree_type(struct opd2515_vfs_fw, fw);
}
