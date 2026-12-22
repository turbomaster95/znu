// static proc, no gen
#include <vfs.h>
#include <string.h>
#include <stdint.h>
#include <symbols.h>
#include <procfs.h>

static vfs_node_t* proc_root = NULL;
static vfs_ops_t proc_root_ops;

asm (
"       .pushsection .rodata, \"a\"\n"
"       .ascii \"CFG_ST\"\n"
"       .global kernel_config_data\n"
"kernel_config_data:\n"
"       .incbin \"kernel/vfs/procfs/configd\"\n"
"       .global kernel_config_data_end\n"
"kernel_config_data_end:\n"
"       .ascii \"CFG_ED\"\n"
"       .popsection\n"
);

extern char kernel_config_data[];
extern char kernel_config_data_end[];

static int config_read(vfs_node_t *node, void* buf, size_t size, size_t offset) {
    (void)node;

    uint64_t total_size = (uintptr_t)kernel_config_data_end - (uintptr_t)kernel_config_data;
    if (offset >= total_size) return 0;
    if (offset + size > total_size) size = total_size - offset;

    memcpy(buf, kernel_config_data + offset, size);
    return (int)size;
}

static vfs_ops_t procfs_config_ops = {
    .read = config_read,
};

static int kallsyms_read(vfs_node_t *node, void* buf, size_t size, size_t offset) {
    (void)node;
    return (int)kallsyms_dump_range((char*)buf, size, offset);
}

static vfs_ops_t procfs_kallsyms_ops = {
    .read = kallsyms_read,
};

void procfs_init(void) {
    proc_root = vfs_create_node("proc", VFS_DIRECTORY);
    if (!proc_root) return;

    proc_root_ops = *proc_root->ops;
    proc_root->ops = &proc_root_ops;

    vfs_add_child(root_node, proc_root);

    vfs_node_t* config_node = vfs_create_node("config", VFS_FILE);
    if (config_node) {
        config_node->ops = &procfs_config_ops;
        config_node->size = (uintptr_t)kernel_config_data_end - (uintptr_t)kernel_config_data;
        vfs_add_child(proc_root, config_node);
    }

    vfs_node_t* kallsyms_node = vfs_create_node("kallsyms", VFS_FILE);
    if (kallsyms_node) {
        kallsyms_node->ops = &procfs_kallsyms_ops;
        kallsyms_node->size = kallsyms_size_bytes();
        vfs_add_child(proc_root, kallsyms_node);
    }
}
