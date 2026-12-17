/* settings.c: the settings: A7HACKS.INI [ssh] (see a7ssh.c). */
#include "a7ssh.h"

/* ---- settings: A7HACKS.INI [ssh] ---- */
struct settings cfg;

static char *trim(char *s) {
    while (isspace((unsigned char)*s)) s++;
    char *e = s + strlen(s);
    while (e > s && isspace((unsigned char)e[-1])) *--e = 0;
    return s;
}
const char *const modes[] = {"off", "ro", "rw"};
int mode(const char *v, int def) {
    for (int i = OFF; i <= RW; i++) if (!strcasecmp(v, modes[i])) return i;
    return def;
}
static int onoff(const char *v, int def) {
    if (!strcasecmp(v, "on") || !strcasecmp(v, "yes") || !strcasecmp(v, "true") || !strcmp(v, "1")) return 1;
    if (!strcasecmp(v, "off") || !strcasecmp(v, "no") || !strcasecmp(v, "false") || !strcmp(v, "0")) return 0;
    return def;
}
/* the [ssh] section; as the app reads the rest: a # starts a comment anywhere, keys in any case */
const char *ini = INI;
void readcfg(void) {
    for (int i = 0; i < cfg.nkeys; i++) free(cfg.keys[i]);
    memset(&cfg, 0, sizeof cfg);
    cfg.sftp = RO; cfg.shell = OFF; cfg.port = 22;
    strcpy(cfg.listen, "any");
    strcpy(cfg.ntp, "pool.ntp.org");
    FILE *f = fopen(ini, "r");
    if (!f) return;
    char line[2048];
    int in = 0;
    while (fgets(line, sizeof line, f)) {
        char *h = strchr(line, '#');
        if (h) *h = 0;
        char *l = trim(line);
        if (*l == '[') { char *e = strchr(l, ']'); if (e) { *e = 0; in = !strcasecmp(trim(l + 1), "ssh"); } continue; }
        char *eq = strchr(l, '=');
        if (!in || !eq) continue;
        *eq = 0;
        char *k = trim(l), *v = trim(eq + 1);
        if (!strcasecmp(k, "enabled")) cfg.enabled = onoff(v, 0);
        else if (!strcasecmp(k, "sftp")) cfg.sftp = mode(v, RO);
        else if (!strcasecmp(k, "shell")) cfg.shell = mode(v, OFF);
        else if (!strcasecmp(k, "port")) { int p = atoi(v); if (p > 0 && p < 65536) cfg.port = p; }
        else if (!strcasecmp(k, "listen") && *v && strlen(v) < sizeof cfg.listen) strcpy(cfg.listen, v);
        else if (!strcasecmp(k, "ntp") && strlen(v) < sizeof cfg.ntp) {
            int ok = *v && *v != '-';                /* a name or an address: no option for ntpd */
            for (const char *c = v; ok && *c; c++) ok = isalnum((unsigned char)*c) || strchr(".-:_[]", *c);
            if (!strcasecmp(v, "off")) cfg.ntp[0] = 0;
            else if (ok) strcpy(cfg.ntp, v);
        }
        else if (!strcasecmp(k, "key") && *v && cfg.nkeys < MAXKEYS && !strchr(v, '"')) cfg.keys[cfg.nkeys++] = strdup(v);
    }
    fclose(f);
}
