#include <vfs.h>
#include <vfse.h>
#include <stdint.h>
#include <string.h>

struct cpio_header {
    char magic[6];
    char ino[8];
    char mode[8];
    char uid[8];
    char gid[8];
    char nlink[8];
    char mtime[8];
    char filesize[8];
    char devmajor[8];
    char devminor[8];
    char rdevmajor[8];
    char rdevminor[8];
    char namesize[8];
    char check[8];
} PACKED;

static uint32_t hex8_to_u32(char *s) {
    uint32_t res = 0;
    for (int i = 0; i < 8; i++) {
        res <<= 4;
        if (s[i] >= '0' && s[i] <= '9') res += s[i] - '0';
        else if (s[i] >= 'A' && s[i] <= 'F') res += s[i] - 'A' + 10;
        else if (s[i] >= 'a' && s[i] <= 'f') res += s[i] - 'a' + 10;
    }
    return res;
}

void cpio_parse(void *addr) {
    uint8_t *ptr = (uint8_t*)addr;

    while (1) {
        struct cpio_header *h = (struct cpio_header*)ptr;

        if (strncmp(h->magic, "070701", 6) != 0) break;

        uint32_t filesize = hex8_to_u32(h->filesize);
        uint32_t namesize = hex8_to_u32(h->namesize);
        uint32_t mode     = hex8_to_u32(h->mode);
        uint32_t uid      = hex8_to_u32(h->uid);
        uint32_t gid      = hex8_to_u32(h->gid);

        char *filename = (char*)(ptr + sizeof(struct cpio_header));

        if (strncmp(filename, "TRAILER!!!", 10) == 0) break;

        uint32_t file_type = mode & 0xF000;
        uint8_t *data = ptr + ((sizeof(struct cpio_header) + namesize + 3) & ~3);

        char path_buf[256];
        const char* src = filename;
        while (src[0] == '.' && src[1] == '/') src += 2;
        
        if (src[0] == '/') strncpy(path_buf, src, 255);
        else { path_buf[0] = '/'; strncpy(path_buf + 1, src, 254); }
        path_buf[255] = '\0';

	if (file_type == 0x8000) { // Regular file
            vfs_register_file(path_buf, (uintptr_t)data, filesize);
            vfs_node_t* node = vfs_path_to_node_nofollow(path_buf);
            if (node) {
                node->type = VFS_FILE;
                node->mode = mode & 0xFFF;
                node->uid = uid;
                node->gid = gid;
            }
        } else if (file_type == 0xA000) { // Symlink
            char target_path[256];
            size_t len = (filesize > 255) ? 255 : filesize;
            
            memcpy(target_path, data, len);
            target_path[len] = '\0';

            vfse_symlink(target_path, path_buf);

            vfs_node_t* node = vfs_path_to_node_nofollow(path_buf);
            if (node) {
                node->type = VFS_SYMLINK;
                node->mode = mode & 0xFFF;
                node->uid = uid;
                node->gid = gid;
            }
        } else if (file_type == 0x4000) { // Directory
            // Keep kernel-provided roots (devfs/procfs) and their entries intact.
            vfs_node_t* node = vfs_path_to_node_nofollow(path_buf);
            if (!node) {
                vfs_register_file(path_buf, 0, 0);
                node = vfs_path_to_node_nofollow(path_buf);
            }
            if (node) {
                node->type = VFS_DIRECTORY;
                node->mode = mode & 0xFFF;
                node->uid = uid;
                node->gid = gid;
            }
        }

        ptr = data + ((filesize + 3) & ~3);
    }
}
