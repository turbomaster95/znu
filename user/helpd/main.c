#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <unistd.h>
#include <zipc.h>

#define MAX_PAGES 32
#define MAX_NAME  32
#define MAX_SPEC  3000

typedef struct { char name[MAX_NAME]; char spec[MAX_SPEC]; uint32_t len; } page_t;
static page_t pages[MAX_PAGES];
static int page_count = 0;

static page_t *find_page(const char *name)
{
    for (int i = 0; i < page_count; i++) if (!strcmp(pages[i].name, name)) return &pages[i];
    return NULL;
}

static void append(char *out, uint32_t cap, uint32_t *o, const char *s)
{
    while (s && *s && *o + 1 < cap) out[(*o)++] = *s++;
}

static void render(const char *spec, uint32_t len, char *out, uint32_t cap)
{
    char buf[MAX_SPEC];
    if (len >= sizeof(buf)) len = sizeof(buf)-1;
    memcpy(buf, spec, len); buf[len] = '\0';

    char *line1 = buf;
    char *rest = strchr(line1, '\n');
    if (rest) { *rest++ = '\0'; } else { rest = line1 + strlen(line1); }

    char *name = line1;
    char *usage = strchr(name, '\t');
    char *desc = NULL;
    if (usage) { *usage++ = '\0'; desc = strchr(usage, '\t'); if (desc) { *desc++ = '\0'; } }
    if (!usage) usage = (char*)"";
    if (!desc) desc = (char*)"";

    uint32_t o = 0;
    append(out, cap, &o, "Usage: "); append(out, cap, &o, name);
    if (usage[0]) { append(out, cap, &o, " "); append(out, cap, &o, usage); }
    append(out, cap, &o, "\n");
    if (desc[0]) { append(out, cap, &o, desc); append(out, cap, &o, "\n"); }

    if (rest[0]) {
        append(out, cap, &o, "\nOptions:\n");
        char *p = rest;
        while (*p) {
            char *line = p;
            char *nl = strchr(p, '\n');
            if (nl) { *nl = '\0'; p = nl + 1; } else { p = line + strlen(line); }
            if (!*line) continue;
            char *flags = line;
            char *arg = strchr(flags, '\t');
            char *dsc = NULL;
            if (arg) { *arg++ = '\0'; dsc = strchr(arg, '\t'); if (dsc) { *dsc++ = '\0'; } }
            if (!arg) arg = (char*)"";
            if (!dsc) dsc = (char*)"";

            append(out, cap, &o, "  ");
            append(out, cap, &o, flags);
            uint32_t col = 2 + (uint32_t)strlen(flags);
            if (arg[0]) { append(out, cap, &o, " "); append(out, cap, &o, arg); col += 1 + (uint32_t)strlen(arg); }
            uint32_t pad = col < 28 ? 28 - col : 2;
            while (pad-- && o + 1 < cap) out[o++] = ' ';
            append(out, cap, &o, dsc);
            append(out, cap, &o, "\n");
        }
    }
    out[o] = '\0';
}

static int handle(void *ctx, const struct zipc_msg *req, struct zipc_msg *rep)
{
    (void)ctx;
    rep->label = (uint64_t)-1;
    if (req->label == 1 && req->data && req->data_len) {
        const char *buf = (const char *)(uintptr_t)req->data;
        uint32_t n = req->data_len; if (n > MAX_SPEC-1) n = MAX_SPEC-1;
        char name[MAX_NAME]; uint32_t i=0;
        while (i<n && buf[i] && buf[i]!='\t' && buf[i]!='\n' && i<MAX_NAME-1) { name[i]=buf[i]; i++; }
        name[i]='\0';
        if (!name[0]) return 0;
        page_t *p = find_page(name);
        if (!p) { if (page_count >= MAX_PAGES) return 0; p = &pages[page_count++]; memset(p,0,sizeof(*p)); strncpy(p->name,name,MAX_NAME-1); }
        memcpy(p->spec, buf, n); p->spec[n]='\0'; p->len = n;
        rep->label = 0; return 0;
    }
    if (req->label == 2 && req->data && req->data_len) {
        char name[MAX_NAME]; uint32_t n=req->data_len < sizeof(name)-1 ? req->data_len : sizeof(name)-1;
        memcpy(name,(void*)(uintptr_t)req->data,n); name[n]='\0';
        while (n>0 && (name[n-1]=='\0'||name[n-1]=='\n'||name[n-1]==' ')) name[--n]='\0';
        page_t *p = find_page(name);
        if (!p) { rep->label = (uint64_t)-2; return 0; }
        static char out[ZIPC_MAX_DATA];
        render(p->spec, p->len, out, sizeof(out));
        rep->data = (uint64_t)out; rep->data_len = (uint32_t)strlen(out); rep->label = 0;
        return 0;
    }
    return 0;
}

int main(void)
{
    pid_t pid = fork();
    if (pid < 0) { printf("helpd: fork failed\n"); return 1; }
    if (pid != 0) { printf("helpd: ready, daemon pid=%d\n", pid); return 0; }
    printf("helpd: daemon started (pid=%d)\n", getpid());
    long port = zipc_port();
    if (port < 0) { printf("helpd: zipc_port failed (%ld)\n", port); return 1; }
    if (zipc_register(port, "helpd") < 0) { printf("helpd: register failed\n"); return 1; }
    printf("helpd: registered port\n");
    static char buf[ZIPC_MAX_DATA];
    zipc_serve((zipc_t)port, handle, NULL, buf, sizeof buf);
    return 0;
}
