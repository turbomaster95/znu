#include <vfse.h>
#include <vfs.h>
#include <string.h>
#include <stdlib.h>
#include <stdio.h>
#include <page.h>
#include <sync.h>
#include <znu/uaccess.h>
#include <syscall.h>

/* vfs extended (VFSe) to make linux programs think they are on linux */

vfse_process_t* vfse_current = NULL;

static vfse_file_t* vfse_alloc_file(void) {
    vfse_file_t* f = kmalloc(sizeof(vfse_file_t));
    if (f) memset(f, 0, sizeof(vfse_file_t));
    return f;
}

static void vfse_free_file(vfse_file_t* f) {
    if (!f) return;

    if (f->pipe) {
        struct vfse_pipe* p = f->pipe;

        /* Mark this end closed when its last reference is gone */
        if (f->flags == VFSE_O_RDONLY) {
            if (p->read_refs > 0 && --p->read_refs == 0) p->read_closed = true;
        } else {
            if (p->write_refs > 0 && --p->write_refs == 0) p->write_closed = true;
        }

        /* Wake the other side so it sees EOF / EPIPE */
        semaphore_signal(&p->data_sem);
        semaphore_signal(&p->space_sem);

        if (--p->ref_count <= 0) {
            if (p->buffer) kfree(p->buffer);
            kfree(p);
        }
    }

    kfree(f);
}

static int vfse_alloc_fd(vfse_file_t* file) {
    if (!vfse_current) return -1;
    for (int i = vfse_current->next_fd; i < VFSE_MAX_FDS; i++) {
        if (!vfse_current->fds[i]) {
            vfse_current->fds[i] = file;
            vfse_current->next_fd = i + 1;
            return i;
        }
    }
    for (int i = 3; i < vfse_current->next_fd; i++) {
        if (!vfse_current->fds[i]) {
            vfse_current->fds[i] = file;
            vfse_current->next_fd = i + 1;
            return i;
        }
    }
    return -1;
}

static void vfse_free_fd(int fd) {
    if (fd < 0 || fd >= VFSE_MAX_FDS) return;
    if (!vfse_current) return;
    vfse_file_t* f = vfse_current->fds[fd];
    if (!f) return;
    f->ref_count--;
    if (f->ref_count <= 0) {
        vfse_free_file(f);
    }
    vfse_current->fds[fd] = NULL;
    if (fd < vfse_current->next_fd) {
        vfse_current->next_fd = fd;
    }
}

static vfse_file_t* vfse_get_file(int fd) {
    if (fd < 0 || fd >= VFSE_MAX_FDS) return NULL;
    if (!vfse_current) return NULL;
    return vfse_current->fds[fd];
}

char* vfse_resolve_path(const char* path, char* out, size_t out_len) {
    if (!path || !out || out_len < 2) return NULL;

    if (path[0] == '/') {
        strncpy(out, path, out_len - 1);
        out[out_len - 1] = '\0';
        return out;
    }

    if (!vfse_current || vfse_current->cwd[0] == '\0') {
        out[0] = '/';
        out[1] = '\0';
    } else {
        size_t cwd_len = strlen(vfse_current->cwd);
        if (cwd_len >= out_len - 1) return NULL;
        strcpy(out, vfse_current->cwd);
        if (out[cwd_len - 1] != '/') {
            out[cwd_len] = '/';
            out[cwd_len + 1] = '\0';
            cwd_len++;
        }
        strncpy(out + cwd_len, path, out_len - cwd_len - 1);
        out[out_len - 1] = '\0';
    }
    return out;
}

static void vfse_fill_stat(vfs_node_t* node, struct vfse_stat* st) {
    memset(st, 0, sizeof(struct vfse_stat));
    if (!node) return;

    st->st_size = node->size;
    st->st_uid = node->uid;
    st->st_gid = node->gid;
    st->st_nlink = 1;
    st->st_ino = (uint32_t)(uintptr_t)node;
    st->st_dev = 0;
    st->st_blksize = 4096;
    st->st_blocks = (node->size + 511) / 512;

    if (node->type == VFS_DIRECTORY) {
        st->st_mode = VFSE_S_IFDIR | (node->mode & 0777);
    } else if (node->type == VFS_FILE) {
        st->st_mode = VFSE_S_IFREG | (node->mode & 0777);
    } else if (node->type == VFS_DEVICE) {
        st->st_mode = VFSE_S_IFCHR | (node->mode & 0777);
    } else if (node->type == VFS_SYMLINK) {
        st->st_mode = VFSE_S_IFLNK | (node->mode & 0777);
    }
}

void vfse_init(void) {
    vfse_current = kmalloc(sizeof(vfse_process_t));
    if (!vfse_current) return;
    memset(vfse_current, 0, sizeof(vfse_process_t));
    vfse_current->cwd[0] = '/';
    vfse_current->cwd[1] = '\0';
    vfse_current->next_fd = 3;
}

int vfse_open(const char* path, int flags, uint32_t mode) {
    (void)mode;
    if (!path) return -1;

    char abspath[4096];
    if (!vfse_resolve_path(path, abspath, sizeof(abspath))) return -1;

    vfs_node_t* node = vfs_path_to_node(abspath);
    if (!node) {
        if (!(flags & VFSE_O_CREAT)) return -1;
        return -1;
    }

    if ((flags & VFSE_O_DIRECTORY) && node->type != VFS_DIRECTORY) {
        return -1;
    }

    vfse_file_t* file = vfse_alloc_file();
    if (!file) return -1;

    file->node = node;
    file->pos = 0;
    file->flags = flags;
    file->ref_count = 1;

    if (flags & VFSE_O_APPEND) {
        file->pos = node->size;
    }

    int fd = vfse_alloc_fd(file);
    if (fd < 0) {
        vfse_free_file(file);
        return -1;
    }
    return fd;
}

int vfse_close(int fd) {
    vfse_file_t* file = vfse_get_file(fd);
    if (!file) return -1;
    vfse_free_fd(fd);
    return 0;
}

ssize_t vfse_read(int fd, void* buf, size_t count) {
    vfse_file_t* file = vfse_get_file(fd);
    if (!file) return -1;
    if (!buf) return -1;

    if (file->pipe) {
        struct vfse_pipe* p = file->pipe;
        if (p->read_closed) return 0;

        /* Block until data is available or writer closes */
        semaphore_wait(&p->data_sem);

        /* EOF: writer closed and ring is empty */
        if (p->write_closed && p->read_pos == p->write_pos)
            return 0;

        size_t n = 0;
        while (n < count && p->read_pos != p->write_pos) {
            ((uint8_t*)buf)[n++] = p->buffer[p->read_pos++];
            if (p->read_pos >= p->size)
                p->read_pos = 0;
        }
        semaphore_signal(&p->space_sem);  /* wake blocked writer */
        return (ssize_t)n;
    }

    if (!file->node || !file->node->ops || !file->node->ops->read)
        return -1;

    int ret = file->node->ops->read(file->node, buf, count, file->pos);
    if (ret > 0) file->pos += ret;
    return (ssize_t)ret;
}

ssize_t vfse_write(int fd, const void* buf, size_t count) {
    vfse_file_t* file = vfse_get_file(fd);
    if (!file) return -1;
    if (!buf) return -1;

    if (file->pipe) {
        struct vfse_pipe* p = file->pipe;
        if (p->write_closed) return -1;

        // Block until space is available or reader closes
        semaphore_wait(&p->space_sem);

        // EPIPE: reader closed
        if (p->read_closed) return -1;

        size_t n = 0;
        while (n < count) {
            size_t next = (p->write_pos + 1) % p->size;
            if (next == p->read_pos) break;  // ring full
            p->buffer[p->write_pos] = ((uint8_t*)buf)[n++];
            p->write_pos = next;
        }
        semaphore_signal(&p->data_sem);  // wake blocked reader
        return (ssize_t)n;
    }

    if (!file->node || !file->node->ops || !file->node->ops->write)
        return -1;

    if (!(file->flags & VFSE_O_WRONLY) && !(file->flags & VFSE_O_RDWR))
        return -1;

    int ret = file->node->ops->write(file->node, buf, count, file->pos);
    if (ret > 0) {
        file->pos += ret;
        if (file->pos > file->node->size) file->node->size = file->pos;
    }
    return (ssize_t)ret;
}

off_t vfse_lseek(int fd, off_t offset, int whence) {
    vfse_file_t* file = vfse_get_file(fd);
    if (!file || !file->node) return -1;
    if (file->pipe) return -1;

    off_t new_pos;
    switch (whence) {
        case VFSE_SEEK_SET: new_pos = offset; break;
        case VFSE_SEEK_CUR: new_pos = (off_t)file->pos + offset; break;
        case VFSE_SEEK_END: new_pos = (off_t)file->node->size + offset; break;
        default: return -1;
    }

    if (new_pos < 0) return -1;
    file->pos = (size_t)new_pos;
    return new_pos;
}

int vfse_dup(int fd) {
    vfse_file_t* file = vfse_get_file(fd);
    if (!file) return -1;
    file->ref_count++;
    int newfd = vfse_alloc_fd(file);
    if (newfd < 0) {
        file->ref_count--;
        return -1;
    }
    return newfd;
}

int vfse_dup2(int oldfd, int newfd) {
    if (oldfd < 0 || oldfd >= VFSE_MAX_FDS) return -1;
    if (newfd < 0 || newfd >= VFSE_MAX_FDS) return -1;
    if (!vfse_current) return -1;

    vfse_file_t* file = vfse_current->fds[oldfd];
    if (!file) return -1;

    if (vfse_current->fds[newfd]) {
        vfse_close(newfd);
    }

    file->ref_count++;
    vfse_current->fds[newfd] = file;
    return newfd;
}

int vfse_fcntl(int fd, int cmd, long arg) {
    vfse_file_t* file = vfse_get_file(fd);
    if (!file) return -1;

    switch (cmd) {
        case VFSE_F_DUPFD: {
            int minfd = (int)arg;
            if (minfd < 0) minfd = 0;
            file->ref_count++;
            for (int i = minfd; i < VFSE_MAX_FDS; i++) {
                if (!vfse_current->fds[i]) {
                    vfse_current->fds[i] = file;
                    return i;
                }
            }
            file->ref_count--;
            return -1;
        }
        case VFSE_F_GETFD:
            return file->fd_flags;
        case VFSE_F_SETFD:
            file->fd_flags = (int)arg;
            return 0;
        case VFSE_F_GETFL:
            return file->flags;
        case VFSE_F_SETFL:
            file->flags = (int)arg;
            return 0;
    }
    return -1;
}

int vfse_stat(const char* path, struct vfse_stat* buf) {
    if (!path || !buf) return -1;

    char abspath[4096];
    if (!vfse_resolve_path(path, abspath, sizeof(abspath))) return -1;

    vfs_node_t* node = vfs_path_to_node(abspath);
    if (!node) return -1;

    vfse_fill_stat(node, buf);
    return 0;
}

int vfse_lstat(const char* path, struct vfse_stat* buf) {
    return vfse_stat(path, buf);
}

int vfse_fstat(int fd, struct vfse_stat* buf) {
    if (!buf) return -1;
    vfse_file_t* file = vfse_get_file(fd);
    if (!file || !file->node) return -1;

    vfse_fill_stat(file->node, buf);
    return 0;
}

int vfse_getdents(int fd, void* buf, size_t count) {
    vfse_file_t* file = vfse_get_file(fd);
    if (!file || !file->node) return -1;
    if (file->node->type != VFS_DIRECTORY) return -1;

    uint8_t* ptr = (uint8_t*)buf;
    int total = 0;

    /* mountpoint - delegate to fs driver */
    if (file->node->is_mountpoint && file->node->ops && file->node->ops->readdir) {
        return file->node->ops->readdir(file->node, file->pos, buf, count);
    }

    /* memfs - walk children */
    vfs_node_t* child = file->node->children;
    uint32_t idx = 0;
    while (child && idx < file->pos) {
        child = child->next;
        idx++;
    }

    while (child) {
        size_t namelen = strlen(child->name);
        if (namelen >= 480) namelen = 479;
        unsigned short reclen = (unsigned short)((19 + namelen + 1 + 7) & ~7);
        if (total + reclen > count) break;

        uint8_t rec[512] = {0};
        struct vfse_dirent* dent = (struct vfse_dirent*)rec;
        dent->d_ino = (uint64_t)(uintptr_t)child;
        dent->d_off = idx + 1;
        dent->d_reclen = reclen;

        switch (child->type) {
            case VFS_DIRECTORY: dent->d_type = DT_DIR; break;
            case VFS_FILE:      dent->d_type = DT_REG; break;
            case VFS_DEVICE:    dent->d_type = DT_CHR; break;
            case VFS_SYMLINK:   dent->d_type = DT_LNK; break;
            default:            dent->d_type = DT_UNKNOWN; break;
        }
        memcpy(dent->d_name, child->name, namelen);

        if (takeout(ptr + total, rec, reclen) < 0) return -1;
        total += reclen;

        child = child->next;
        idx++;
        file->pos++;
    }

    return total;
}

static vfs_node_t* vfse_parent_of(const char* abspath, char* name, size_t name_cap) {
    char parent_path[4096];
    char* last_slash = strrchr(abspath, '/');
    if (!last_slash) return NULL;

    size_t parent_len = last_slash - abspath;
    if (parent_len == 0) parent_len = 1;
    if (parent_len >= sizeof(parent_path)) return NULL;

    memcpy(parent_path, abspath, parent_len);
    parent_path[parent_len] = '\0';

    strncpy(name, last_slash + 1, name_cap - 1);
    name[name_cap - 1] = '\0';
    return vfs_path_to_node(parent_path);
}

int vfse_mkdir(const char* path, uint32_t mode) {
    char abspath[4096];
    if (!vfse_resolve_path(path, abspath, sizeof(abspath))) return -1;
    char name[128];
    vfs_node_t* parent = vfse_parent_of(abspath, name, sizeof(name));
    if (!parent) return -1;
    return vfs_mkdir_node(parent, name, mode ? mode : 0755);
}

int vfse_rmdir(const char* path) {
    char abspath[4096];
    if (!vfse_resolve_path(path, abspath, sizeof(abspath))) return -1;
    char name[128];
    vfs_node_t* parent = vfse_parent_of(abspath, name, sizeof(name));
    if (!parent) return -1;
    return vfs_unlink_node(parent, name, true);
}

int vfse_unlink(const char* path) {
    char abspath[4096];
    if (!vfse_resolve_path(path, abspath, sizeof(abspath))) return -1;
    char name[128];
    vfs_node_t* parent = vfse_parent_of(abspath, name, sizeof(name));
    if (!parent) return -1;
    return vfs_unlink_node(parent, name, false);
}

int vfse_symlink(const char* target, const char* linkpath) {
    if (!target || !linkpath) return -1;
    char abspath[4096];
    if (!vfse_resolve_path(linkpath, abspath, sizeof(abspath))) return -1;
    char name[128];
    vfs_node_t* parent = vfse_parent_of(abspath, name, sizeof(name));
    if (!parent) return -1;
    return vfs_symlink_node(parent, name, target);
}

ssize_t vfse_readlink(const char* path, char* buf, size_t bufsize) {
    if (!path || !buf || !bufsize) return -1;
    char abspath[4096];
    if (!vfse_resolve_path(path, abspath, sizeof(abspath))) return -1;
    vfs_node_t* node = vfs_path_to_node_nofollow(abspath);
    if (!node || node->type != VFS_SYMLINK || !node->link_target) return -1;
    size_t len = strlen(node->link_target);
    if (len >= bufsize) len = bufsize - 1;
    memcpy(buf, node->link_target, len);
    buf[len] = '\0';
    return (ssize_t)len;
}

int vfse_chdir(const char* path) {
    if (!path) return -1;
    if (!vfse_current) return -1;

    char abspath[4096];
    if (!vfse_resolve_path(path, abspath, sizeof(abspath))) return -1;

    vfs_node_t* node = vfs_path_to_node(abspath);
    if (!node) return -1;
    if (node->type != VFS_DIRECTORY) return -1;

    strncpy(vfse_current->cwd, abspath, sizeof(vfse_current->cwd) - 1);
    vfse_current->cwd[sizeof(vfse_current->cwd) - 1] = '\0';
    return 0;
}

char* vfse_getcwd(char* buf, size_t size) {
    if (!buf || size == 0) return NULL;
    if (!vfse_current) {
        takeout(buf, "", 1);
        return buf;
    }
    return takeout_str(buf, vfse_current->cwd, size) < 0 ? NULL : buf;
}

int vfse_access(const char* path, int mode) {
    char abspath[4096];
    if (!vfse_resolve_path(path, abspath, sizeof(abspath))) return -1;

    vfs_node_t* node = vfs_path_to_node(abspath);
    if (!node) return -1;

    (void)mode;
    return 0;
}

int vfse_pipe(int pipefd[2]) {
    if (!pipefd) return -1;

    struct vfse_pipe* p = kmalloc(sizeof(struct vfse_pipe));
    if (!p) return -1;
    p->size = 4096;
    p->buffer = kmalloc(p->size);
    if (!p->buffer) {
        kfree(p);
        return -1;
    }
    p->read_pos = 0;
    p->write_pos = 0;
    p->read_closed = false;
    p->write_closed = false;
    p->read_refs = 1;
    p->write_refs = 1;
    p->ref_count = 2;

    semaphore_init(&p->data_sem, 0);  // no data yet
    semaphore_init(&p->space_sem, 1); // space available (non-empty ring)

    vfse_file_t* reader = vfse_alloc_file();
    vfse_file_t* writer = vfse_alloc_file();
    if (!reader || !writer) {
        if (reader) vfse_free_file(reader);
        if (writer) vfse_free_file(writer);
        kfree(p->buffer);
        kfree(p);
        return -1;
    }

    reader->pipe = p;
    writer->pipe = p;
    reader->ref_count = 1;
    writer->ref_count = 1;
    reader->flags = VFSE_O_RDONLY;
    writer->flags = VFSE_O_WRONLY;

    pipefd[0] = vfse_alloc_fd(reader);
    pipefd[1] = vfse_alloc_fd(writer);

    if (pipefd[0] < 0 || pipefd[1] < 0) {
        if (pipefd[0] >= 0) vfse_close(pipefd[0]);
        if (pipefd[1] >= 0) vfse_close(pipefd[1]);
        return -1;
    }
    return 0;
}

int vfse_mount(const char* source, const char* target,
               const char* fstype, unsigned long flags,
               const void* data) {
    (void)flags; (void)data;
    if (!source || !target || !fstype) return -1;

    char abspath[4096];
    if (!vfse_resolve_path(target, abspath, sizeof(abspath))) return -1;

    if (vfs_mount(source, fstype, abspath)) return 0;
    return -1;
}

int vfse_umount(const char* target) {
    if (!target) return -1;
    (void)target;
    return -1;
}
