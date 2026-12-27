/* The built-in COMMAND.COM of the DOS emulator: a small command interpreter for
 * programs that start others through COMSPEC. Tiny model, no C library.
 * Build with build.py, which also writes ../xxemul_dos_command_com.inc. */
typedef unsigned char u8;
typedef unsigned short u16;
typedef unsigned long u32;

#define LINE 256
#define PATHLEN 80
#define DEPTH 5
#define ENV_ROOM 512

struct regs { u16 ax, bx, cx, dx, si, di, ds, es, carry; };
struct regs R = {0};
volatile u8 broken = 0;
#pragma aux R "_*"
#pragma aux broken "_*"
extern void int21(void);
extern void int10(void);
extern void exec(void);
extern int main(void);

struct dta { u8 reserved[21]; u8 attr; u16 time, date; u32 size; char name[13]; u8 pad[1]; };
struct batch { char file[PATHLEN]; u32 pos; char args[128]; u8 echo; };

static struct batch batches[DEPTH];
static int batch_level;                 /* number of active batch files */
static u8 echo_on = 1, leaving;
static u8 pipe_level;
static u8 result;                       /* ERRORLEVEL */
static u16 psp_seg, env_seg, env_size;
static char copy_buffer[1024];
static char input[130];

static u16 get_cs(void);
#pragma aux get_cs = "mov ax,cs" value [ax];
static u8 peek(u16 seg, u16 off);
#pragma aux peek = "mov es,dx" "mov al,es:[bx]" parm [dx] [bx] value [al] modify [es];
static void poke(u16 seg, u16 off, u8 v);
#pragma aux poke = "mov es,dx" "mov es:[bx],al" parm [dx] [bx] [al] modify [es];
static u32 mul(u16 a, u16 b);
#pragma aux mul = "mul dx" parm [ax] [dx] value [dx ax];
static u16 udiv(u16 hi, u16 lo, u16 by, u16 *rem);
#pragma aux udiv = "div bx" "mov [si],dx" parm [dx] [ax] [bx] [si] value [ax] modify [dx];

static int length(const char *s) { int n = 0; while (s[n]) ++n; return n; }
static char upper(char c) { return c >= 'a' && c <= 'z' ? (char)(c - 32) : c; }
static int blank(char c) { return c == ' ' || c == '\t'; }
static int delimiter(char c) { return blank(c) || c == ',' || c == ';' || c == '='; }
static char *skip(char *s) { while (delimiter(*s)) ++s; return s; }
static char *spaces(char *s) { while (blank(*s)) ++s; return s; }

/* Copies at most room - 1 characters; returns the end of the copy. */
static char *copy(char *to, const char *from, int room)
{
    while (*from && --room > 0) *to++ = *from++;
    *to = 0;
    return to;
}
static void append(char *to, const char *from, int room)
{
    int n = length(to);
    copy(to + n, from, room - n);
}
static int same(const char *a, const char *b)
{
    while (*a && upper(*a) == upper(*b)) ++a, ++b;
    return upper(*a) == upper(*b);
}
static int has(const char *s, char c) { while (*s) if (*s++ == c) return 1; return 0; }
static int wild(const char *s) { return has(s, '*') || has(s, '?'); }

static u16 dos(u16 ax, u16 bx, u16 cx, u16 dx)
{
    R.ax = ax; R.bx = bx; R.cx = cx; R.dx = dx;
    R.ds = R.es = psp_seg;
    int21();
    return R.ax;
}
static void write(int handle, const char *data, u16 size) { if (size) dos(0x4000, handle, size, (u16)data); }
static void put(const char *s) { write(1, s, length(s)); }
static void line(const char *s) { put(s); put("\r\n"); }
static void putch(char c) { write(1, &c, 1); }

static void number(u32 value, int width)
{
    char text[12];
    int at = 11;
    u16 rem, hi, lo;
    text[11] = 0;
    do {
        hi = udiv(0, (u16)(value >> 16), 10, &rem);
        lo = udiv(rem, (u16)value, 10, &rem);
        value = ((u32)hi << 16) | lo;
        text[--at] = (char)('0' + rem);
    } while (value);
    width -= 11 - at;
    while (width-- > 0) putch(' ');
    put(text + at);
}
static void two(u16 value)
{
    u16 rem;
    putch((char)('0' + udiv(0, value, 10, &rem)));
    putch((char)('0' + rem));
}
static u16 parse_number(char **s)
{
    u16 v = 0;
    while (**s >= '0' && **s <= '9') v = v * 10 + (*(*s)++ - '0');
    return v;
}

/* ---- environment: a private block the children inherit ---- */
static void environment_init(void)
{
    u16 old = peek(psp_seg, 0x2c) | (peek(psp_seg, 0x2d) << 8), size = 0, i;
    if (old) while (peek(old, size) || peek(old, size + 1)) if (++size > 0x7000) break;
    env_size = (size + 2 + ENV_ROOM) & 0xfff0;
    env_seg = dos(0x4800, env_size >> 4, 0, 0);
    if (R.carry) { env_seg = old; env_size = size + 2; return; }
    for (i = 0; i < env_size; ++i) poke(env_seg, i, old && i < size ? peek(old, i) : 0);
    poke(psp_seg, 0x2c, (u8)env_seg);
    poke(psp_seg, 0x2d, (u8)(env_seg >> 8));
}
static u16 env_end(void)
{
    u16 at = 0;
    while (peek(env_seg, at)) { while (peek(env_seg, at)) ++at; ++at; }
    return at;
}
/* Offset of the variable's string, or 0xffff; *value is the offset after '='. */
static u16 env_find(const char *name, u16 *value)
{
    u16 at = 0, i;
    while (peek(env_seg, at)) {
        for (i = 0; name[i] && upper(name[i]) == upper(peek(env_seg, at + i)); ++i) ;
        if (!name[i] && peek(env_seg, at + i) == '=') { *value = at + i + 1; return at; }
        while (peek(env_seg, at)) ++at;
        ++at;
    }
    return 0xffff;
}
static int env_get(const char *name, char *to, int room)
{
    u16 at;
    *to = 0;
    if (env_find(name, &at) == 0xffff) return 0;
    while (--room > 0 && (*to = peek(env_seg, at)) != 0) ++to, ++at;
    *to = 0;
    return 1;
}
static void env_set(const char *name, const char *value)
{
    u16 at, from, end = env_end(), ignored;
    at = env_find(name, &ignored);
    if (at != 0xffff) {
        from = at;
        while (peek(env_seg, from)) ++from;
        ++from;
        while (from <= end) poke(env_seg, at++, peek(env_seg, from++));
        end = env_end();
    }
    if (!*value) return;
    if (end + length(name) + length(value) + 3 > env_size) { line("Out of environment space"); return; }
    while (*name) poke(env_seg, end++, upper(*name++));
    poke(env_seg, end++, '=');
    while (*value) poke(env_seg, end++, *value++);
    poke(env_seg, end, 0);
    poke(env_seg, end + 1, 0);
}
static void env_show(void)
{
    u16 at = 0;
    char c;
    while (peek(env_seg, at)) {
        while ((c = peek(env_seg, at++)) != 0) putch(c);
        put("\r\n");
    }
}

/* ---- files ---- */
static int attributes(const char *path)
{
    dos(0x4300, 0, 0, (u16)path);
    return R.carry ? -1 : R.cx;
}
static int is_file(const char *path) { int a = attributes(path); return a >= 0 && !(a & 0x10); }
static int find_first(struct dta *d, const char *path, int attr)
{
    dos(0x1a00, 0, 0, (u16)d);
    dos(0x4e00, 0, attr, (u16)path);
    return !R.carry;
}
static int find_next(struct dta *d)
{
    dos(0x1a00, 0, 0, (u16)d);
    dos(0x4f00, 0, 0, 0);
    return !R.carry;
}
/* The part of a path after its last separator. */
static char *leaf(char *path)
{
    char *p = path;
    while (*path) { if (*path == '\\' || *path == '/' || *path == ':') p = path + 1; ++path; }
    return p;
}
static int is_directory(char *path)
{
    char *l = leaf(path);
    int a;
    if (!*l || (l[0] == '.' && (!l[1] || (l[1] == '.' && !l[2])))) return *path != 0;
    if (wild(path)) return 0;
    a = attributes(path);
    return a >= 0 && (a & 0x10);
}
/* Appends "\" when the directory needs it, then the name. */
static void join(char *path, const char *name)
{
    int n = length(path);
    if (n && path[n - 1] != '\\' && path[n - 1] != '/' && path[n - 1] != ':') append(path, "\\", PATHLEN);
    append(path, name, PATHLEN);
}
/* Fills the wildcards of pattern from name ("A.TXT", "*.BAK" -> "A.BAK"). */
static void map_name(const char *name, const char *pattern, char *to)
{
    int part, n, i, limit;
    char field[9];
    for (part = 0; part < 2; ++part) {
        limit = part ? 3 : 8;
        for (n = 0; *name && *name != '.' ; ++name) if (n < limit) field[n++] = *name;
        for (i = 0; *pattern && *pattern != '.'; ++pattern) {
            if (*pattern == '*') { while (i < n) *to++ = field[i++]; i = limit; }
            else if (i < limit) {
                if (*pattern != '?') *to++ = *pattern;
                else if (i < n) *to++ = field[i];
                ++i;
            }
        }
        if (*name) ++name;
        if (part || !*pattern) break;
        ++pattern;
        *to++ = '.';
    }
    if (to[-1] == '.') --to;
    *to = 0;
}
/* Next argument; switches ("/X") are returned through *switches as a bit set of letters. */
static char *argument(char **s, char *to, int room, u32 *switches)
{
    char *p = skip(*s), *start = to;
    while (*p == '/') {
        ++p;
        if (switches && upper(*p) >= 'A' && upper(*p) <= 'Z') *switches |= 1UL << (upper(*p) - 'A');
        while (*p && !delimiter(*p) && *p != '/') ++p;
        p = skip(p);
    }
    while (*p && !delimiter(*p) && *p != '/' && *p != '+') { if (--room > 0) *to++ = *p; ++p; }
    *to = 0;
    *s = p;
    return start;
}
#define SWITCH(set, c) ((set) & (1UL << ((c) - 'A')))

static char key(void) { return (char)dos(0x0800, 0, 0, 0); }
static int confirm(const char *question)
{
    char c;
    put(question);
    do {
        c = upper(key());
        if (broken) { broken = 0; c = 'N'; }
    } while (c != 'Y' && c != 'N' && c != 26 && c);
    if (c == 'Y' || c == 'N') putch(c);
    put("\r\n");
    return c == 'Y';
}
static void pause(const char *text)
{
    put(text);
    if (!key()) key();
    put("\r\n");
}
static void failed(const char *text) { line(text); result = 1; }

/* ---- internal commands ---- */
static void current_directory(char *to, char drive)
{
    u8 d = drive ? (u8)(upper(drive) - 'A') : (u8)dos(0x1900, 0, 0, 0);
    to[0] = (char)('A' + d); to[1] = ':'; to[2] = '\\'; to[3] = 0;
    R.ax = 0x4700; R.dx = d + 1; R.si = (u16)(to + 3); R.ds = psp_seg;
    int21();
}
static void show_volume(char drive)
{
    struct dta d;
    char pattern[8], *n;
    pattern[0] = drive; copy(pattern + 1, ":\\*.*", 7);
    put(" Volume in drive "); putch(drive);
    if (find_first(&d, pattern, 8) && (d.attr & 8)) {
        put(" is ");
        for (n = d.name; *n; ++n) if (*n != '.') putch(*n);
        put("\r\n");
    } else line(" has no label");
}
static void do_dir(char *s)
{
    struct dta d;
    char path[PATHLEN], shown[PATHLEN], *l, *n;
    u32 sw = 0, bytes = 0;
    u16 files = 0, col, h, rows = 4;
    int ok;
    argument(&s, path, PATHLEN - 13, &sw);
    { char rest[4]; argument(&s, rest, 4, &sw); }
    if (path[0] && path[1] == ':' && !path[2]) ;
    else if (path[0] && is_directory(path)) { if (*leaf(path)) join(path, ""); }
    current_directory(shown, (char)(path[0] && path[1] == ':' ? path[0] : 0));
    l = leaf(path);
    if (l != path && !(l == path + 2 && path[1] == ':')) {
        if (path[1] == ':') { shown[2] = 0; append(shown, path + 2, PATHLEN); }
        else if (path[0] == '\\') { shown[2] = 0; append(shown, path, PATHLEN); }
        else join(shown, path);
        n = leaf(shown);
        *n = 0;
        if (n > shown + 3) n[-1] = 0;
    }
    if (!*l) append(path, "*.*", PATHLEN);
    else if (!has(l, '.')) append(path, ".*", PATHLEN);
    if (!SWITCH(sw, 'B')) {
        put("\r\n"); show_volume(upper(shown[0]));
        put(" Directory of ");
        for (n = shown; *n; ++n) putch(upper(*n));
        put("\r\n\r\n");
    }
    col = 0;
    for (ok = find_first(&d, path, 0x10); ok && !broken; ok = find_next(&d)) {
        if (SWITCH(sw, 'B')) { if (d.name[0] != '.') { line(d.name); ++files; } continue; }
        ++files;
        bytes += d.size;
        if (SWITCH(sw, 'W')) {
            h = 16 - length(d.name);
            if (d.attr & 0x10) { putch('['); put(d.name); putch(']'); h -= 2; } else put(d.name);
            if (++col == 5) { col = 0; put("\r\n"); ++rows; } else while (h-- > 0 && h < 16) putch(' ');
        } else {
            n = d.name;
            for (h = 0; h < 12; ++h) {
                if (h == 8) { if (*n == '.') ++n; putch(' '); continue; }
                if (*n && (*n != '.' || d.name[0] == '.') ) putch(*n++); else putch(' ');
            }
            if (d.attr & 0x10) put(" <DIR>     "); else number(d.size, 11);
            putch(' ');
            two((d.date >> 5) & 15); putch('-'); two(d.date & 31); putch('-');
            { u16 y = (d.date >> 9) + 80; two(y >= 100 ? y - 100 : y); }
            h = d.time >> 11;
            number(h % 12 ? h % 12 : 12, 4); putch(':'); two((d.time >> 5) & 63); line(h >= 12 ? "p" : "a");
            ++rows;
        }
        if (SWITCH(sw, 'P') && rows >= 23) { rows = 0; pause("Press any key to continue . . ."); }
    }
    if (col) put("\r\n");
    if (!files) { failed("File not found"); return; }
    if (SWITCH(sw, 'B')) return;
    number(files, 9); put(" file(s) "); number(bytes, 10); line(" bytes");
    dos(0x3600, 0, 0, upper(shown[0]) - 'A' + 1);
    if (R.ax != 0xffff) {
        u16 clusters = R.bx;
        bytes = mul(R.ax, R.cx);
        bytes = mul((u16)bytes, clusters) + (mul((u16)(bytes >> 16), clusters) << 16);
        number(bytes, 28); line(" bytes free");
    }
}
static int open_read(const char *path)
{
    u16 h = dos(0x3d00, 0, 0, (u16)path);
    return R.carry ? -1 : (int)h;
}
static int is_device(int handle) { dos(0x4400, handle, 0, 0); return !R.carry && (R.dx & 0x80); }

/* Copies one file into an open handle; returns 0 when the target is full. */
static int pour(int from, int to)
{
    int device = is_device(from);
    u16 n, i;
    for (;;) {
        n = dos(0x3f00, from, sizeof copy_buffer, (u16)copy_buffer);
        if (R.carry || !n || broken) return 1;
        if (device) for (i = 0; i < n; ++i) if (copy_buffer[i] == 26) {
            write(to, copy_buffer, i);
            return 1;
        }
        if (dos(0x4000, to, n, (u16)copy_buffer) != n || R.carry) return 0;
        if (device && n < 2) return 1;
    }
}
static void do_type(char *s)
{
    char path[PATHLEN];
    int h;
    if (!*argument(&s, path, PATHLEN, 0)) { failed("Required parameter missing"); return; }
    h = is_directory(path) ? -1 : open_read(path);
    if (h < 0) { put("File not found - "); failed(path); return; }
    pour(h, 1);
    dos(0x3e00, h, 0, 0);
}
static void do_copy(char *s)
{
    static char target[PATHLEN], to[PATHLEN], from[PATHLEN], source[PATHLEN];
    struct dta d;
    char *p, *l, *t;
    int joined = 0, in, out = -1, ok, first = 1, to_dir;
    u16 count = 0;
    u32 sw = 0;
    p = s;
    for (;;) {                          /* find the target: the argument no '+' leads to */
        argument(&p, source, PATHLEN, &sw);
        p = spaces(p);
        if (*p != '+') break;
        ++p; joined = 1;
    }
    argument(&p, target, PATHLEN - 14, &sw);
    argument(&p, to, PATHLEN, &sw);
    p = s;
    argument(&p, source, PATHLEN, 0);
    if (!*source) { failed("Required parameter missing"); return; }
    if (joined && !*target) { append(target, source, PATHLEN); }
    to_dir = !*target || is_directory(target) || (target[1] == ':' && !target[2]);
    for (;;) {
        if (is_directory(source)) join(source, "*.*");
        l = leaf(source);
        ok = find_first(&d, source, 0);
        if (!ok) {                      /* a device such as CON has no directory entry */
            in = wild(source) ? -1 : open_read(source);
            if (in >= 0) { ok = is_device(in); dos(0x3e00, in, 0, 0); }
            if (!ok && !joined) { put("File not found - "); line(source); result = 1; break; }
            copy(d.name, l, 13);
        }
        while (ok && !broken) {
            copy(from, source, PATHLEN);
            copy(leaf(from), d.name, 14);
            copy(to, target, PATHLEN);
            if (to_dir) { if (*to) join(to, d.name); else copy(to, d.name, PATHLEN); }
            else { t = leaf(target); map_name(d.name, t, leaf(to)); }
            if (joined && !first && same(from, to)) { ok = find_next(&d); continue; }
            if (!joined && same(from, to)) { failed("File cannot be copied onto itself"); goto done; }
            in = open_read(from);
            if (in < 0) { put("File not found - "); failed(from); goto done; }
            if (wild(source)) line(from);
            if (joined && first && same(from, to)) {
                out = dos(0x3d02, 0, 0, (u16)to);
                if (!R.carry) dos(0x4202, out, 0, 0);
            } else {
                if (!joined || first) { out = dos(0x3c00, 0, 0, (u16)to); if (R.carry) out = -1; }
                if (out < 0) { dos(0x3e00, in, 0, 0); put("File creation error - "); failed(to); goto done; }
                ok = pour(in, out);
                if (!ok) { dos(0x3e00, in, 0, 0); failed("Insufficient disk space"); goto done; }
            }
            if (!joined) {
                if (!is_device(in) && !is_device(out)) {
                    dos(0x5700, in, 0, 0);
                    dos(0x5701, out, R.cx, R.dx);
                }
                dos(0x3e00, out, 0, 0); out = -1; ++count;
            } else count = 1;
            first = 0;
            dos(0x3e00, in, 0, 0);
            ok = find_next(&d);
        }
        p = spaces(p);
        if (!joined || *p != '+') break;
        ++p;
        argument(&p, source, PATHLEN, 0);
    }
done:
    if (out >= 0) dos(0x3e00, out, 0, 0);
    number(count, 9); line(" file(s) copied");
}
static void do_del(char *s)
{
    char path[PATHLEN], file[PATHLEN], *l;
    struct dta d;
    u32 sw = 0;
    int ok;
    if (!*argument(&s, path, PATHLEN - 13, &sw)) { failed("Required parameter missing"); return; }
    if (is_directory(path)) join(path, "*.*");
    l = leaf(path);
    if ((same(l, "*.*") || same(l, "*")) &&
        !confirm("All files in directory will be deleted!\r\nAre you sure (Y/N)?")) return;
    ok = find_first(&d, path, 0);
    if (!ok) { failed("File not found"); return; }
    for (; ok && !broken; ok = find_next(&d)) {
        copy(file, path, PATHLEN);
        copy(leaf(file), d.name, 14);
        if (SWITCH(sw, 'P')) { put(file); if (!confirm(",    Delete (Y/N)?")) continue; }
        dos(0x4100, 0, 0, (u16)file);
        if (R.carry) { put(file); failed("  Access denied"); }
    }
}
static void do_ren(char *s)
{
    char path[PATHLEN], name[PATHLEN], from[PATHLEN], to[PATHLEN];
    struct dta d;
    int ok;
    argument(&s, path, PATHLEN - 13, 0);
    if (!*argument(&s, name, 13, 0)) { failed("Required parameter missing"); return; }
    ok = !has(name, '\\') && !has(name, ':');
    if (!ok) { failed("Invalid filename or file not found"); return; }
    ok = find_first(&d, path, 0x10);
    if (!ok) { failed("Duplicate file name or file not found"); return; }
    for (; ok; ok = find_next(&d)) {
        if (d.name[0] == '.') continue;
        copy(from, path, PATHLEN); copy(leaf(from), d.name, 14);
        copy(to, path, PATHLEN); map_name(d.name, name, leaf(to));
        R.ax = 0x5600; R.dx = (u16)from; R.di = (u16)to; R.cx = 0; R.ds = R.es = psp_seg;
        int21();
        if (R.carry) { failed("Duplicate file name or file not found"); return; }
    }
}
static void directory(char *s, u16 function, const char *error)
{
    char path[PATHLEN];
    int n;
    argument(&s, path, PATHLEN, 0);
    if (!*path || (function == 0x3b00 && path[1] == ':' && !path[2])) {
        if (function != 0x3b00) { failed("Required parameter missing"); return; }
        current_directory(input, path[0]);
        line(input);
        return;
    }
    n = length(path);
    if (n > 1 && path[n - 1] == '\\' && path[n - 2] != ':') path[n - 1] = 0;
    dos(function, 0, 0, (u16)path);
    if (R.carry) failed(error);
}
static void do_cls(void)
{
    u8 mode;
    R.ax = 0x0f00; int10();
    mode = (u8)R.ax & 0x7f;
    if (mode > 3 && mode != 7) { R.ax = mode; int10(); return; }
    R.dx = 0x1800 | ((R.ax >> 8) - 1);
    { u8 rows = peek(0x40, 0x84); if (rows) R.dx = (rows << 8) | (R.dx & 0xff); }
    R.ax = 0x0600; R.bx = 0x0700; R.cx = 0; int10();
    R.ax = 0x0f00; int10();
    R.ax = 0x0200; R.dx = 0; int10();
}
static void do_date(char *s, int time)
{
    static const char days[] = "SunMonTueWedThuFriSat";
    u16 a, b, c = 0;
    s = skip(s);
    if (*s >= '0' && *s <= '9') {
        a = parse_number(&s); if (*s) ++s;
        b = parse_number(&s); if (*s) { ++s; c = parse_number(&s); }
        if (time) dos(0x2d00, 0, (a << 8) | b, c << 8);
        else dos(0x2b00, 0, c < 80 ? c + 2000 : c < 100 ? c + 1900 : c, (a << 8) | b);
        if ((u8)R.ax) failed(time ? "Invalid time" : "Invalid date");
        return;
    }
    if (time) {
        dos(0x2c00, 0, 0, 0);
        a = R.cx; b = R.dx;
        put("Current time is ");
        c = a >> 8;
        number(c % 12 ? c % 12 : 12, 2); putch(':'); two(a & 255); putch(':'); two(b >> 8); putch('.'); two(b & 255);
        line(c >= 12 ? "p" : "a");
    } else {
        u8 day = (u8)dos(0x2a00, 0, 0, 0);
        a = R.cx; b = R.dx;
        put("Current date is ");
        write(1, days + day * 3, 3);
        putch(' '); two(b >> 8); putch('-'); two(b & 255); putch('-'); number(a, 0); put("\r\n");
    }
}
static void show_version(void)
{
    u16 v = dos(0x3000, 0, 0, 0);
    put("\r\nCX COMMAND, DOS version "); number(v & 255, 0); putch('.'); two(v >> 8); put("\r\n\r\n");
}

/* ---- running commands ---- */
static void run(char *command);

/* Finds the program for a command name: 1 = program, 2 = batch file, 0 = none. */
static int try_file(char *path)
{
    static const char *const ext[] = {".COM", ".EXE", ".BAT"};
    char *l = leaf(path);
    int n = length(path), i;
    if (has(l, '.')) {
        char *e = l;
        while (*e != '.') ++e;
        for (i = 0; i < 3; ++i) if (same(e, ext[i])) return is_file(path) ? (i == 2 ? 2 : 1) : 0;
        return 0;
    }
    for (i = 0; i < 3; ++i) {
        copy(path + n, ext[i], 5);
        if (is_file(path)) return i == 2 ? 2 : 1;
    }
    path[n] = 0;
    return 0;
}
static int find_program(const char *name, char *path)
{
    int kind, n;
    u16 at;
    char c;
    copy(path, name, PATHLEN - 5);
    if (wild(path)) return 0;
    kind = try_file(path);
    if (kind || leaf((char *)name) != name) return kind;
    if (env_find("PATH", &at) == 0xffff) return 0;
    for (;;) {
        for (n = 0; (c = peek(env_seg, at)) != 0 && c != ';'; ++at) if (n < PATHLEN - 20) path[n++] = c;
        path[n] = 0;
        if (n) { join(path, name); kind = try_file(path); if (kind) return kind; }
        if (!c) return 0;
        ++at;
    }
}
static void start_program(char *path, char *args)
{
    static u8 tail[129], fcb[32];
    static u16 block[7];
    int n = length(args);
    char *p = args;
    if (n > 126) n = 126;
    tail[0] = (u8)n;
    copy((char *)tail + 1, args, n + 1);
    tail[n + 1] = 13;
    for (n = 0; n < 2; ++n) {           /* default FCBs from the first two arguments */
        R.ax = 0x2901; R.si = (u16)p; R.di = (u16)(fcb + n * 16); R.ds = R.es = psp_seg;
        int21();
        p = (char *)R.si;
        while (*p && !delimiter(*p)) ++p;
    }
    block[0] = 0;
    block[1] = (u16)tail; block[2] = psp_seg;
    block[3] = (u16)fcb; block[4] = psp_seg;
    block[5] = (u16)(fcb + 16); block[6] = psp_seg;
    R.dx = (u16)path; R.bx = (u16)block;
    exec();
    if (R.carry) {
        n = R.ax;
        failed(n == 8 ? "Insufficient memory" : n == 11 || n == 193 ? "Error in EXE file" : "Cannot execute program");
        return;
    }
    result = (u8)dos(0x4d00, 0, 0, 0);
}

/* Reads the next line of the current batch file; 0 at its end. */
static int batch_line(char *to)
{
    struct batch *b = &batches[batch_level - 1];
    static char chunk[128];
    int h = open_read(b->file), n, i, used = 0;
    if (h < 0) { failed("Batch file missing"); return 0; }
    dos(0x4200, h, (u16)(b->pos >> 16), (u16)b->pos);
    for (;;) {
        n = dos(0x3f00, h, sizeof chunk, (u16)chunk);
        if (R.carry || n <= 0) break;
        for (i = 0; i < n; ++i) {
            if (chunk[i] == 26) { n = 0; break; }
            ++b->pos;
            if (chunk[i] == '\n') { dos(0x3e00, h, 0, 0); to[used] = 0; return 1; }
            if (chunk[i] != '\r' && used < LINE - 1) to[used++] = chunk[i];
        }
        if (!n) break;
    }
    dos(0x3e00, h, 0, 0);
    to[used] = 0;
    return used != 0;
}
static char *batch_argument(int index)
{
    static char text[128];
    char *s = batches[batch_level - 1].args, *t = text;
    for (;;) {
        s = skip(s);
        if (!index--) break;
        if (!*s) break;
        while (*s && !delimiter(*s)) ++s;
    }
    while (*s && !delimiter(*s)) *t++ = *s++;
    *t = 0;
    return text;
}
/* Replaces %0..%9, %NAME% and %% in a batch line. */
static void expand(const char *from, char *to)
{
    static char value[LINE];
    char name[32], *end = to + LINE - 1;
    const char *p;
    int n;
    while (*from && to < end) {
        if (*from != '%') { *to++ = *from++; continue; }
        ++from;
        if (*from == '%') { *to++ = *from++; continue; }
        if (*from >= '0' && *from <= '9') { p = batch_argument(*from++ - '0'); }
        else {
            for (n = 0, p = from; *p && *p != '%'; ++p) if (n < 31) name[n++] = *p;
            name[n] = 0;
            if (!*p) continue;
            from = p + 1;
            env_get(name, value, LINE);
            p = value;
        }
        while (*p && to < end) *to++ = *p++;
    }
    *to = 0;
}
static void enter_batch(char *path, char *name, char *args)
{
    struct batch *b;
    if (batch_level == DEPTH) { failed("Batch files nested too deeply"); return; }
    b = &batches[batch_level++];
    copy(b->file, path, PATHLEN);
    if (path[1] != ':') {               /* the batch file may change the directory */
        char full[PATHLEN];
        current_directory(full, 0);
        if (path[0] == '\\') full[2] = 0;
        if (path[0] == '\\') append(full, path, PATHLEN); else join(full, path);
        copy(b->file, full, PATHLEN);
    }
    copy(b->args, name, 80);
    append(b->args, " ", 128);
    append(b->args, args, 128);
    b->pos = 0;
    b->echo = echo_on;
}
static void show_prompt(void)
{
    char text[64], path[PATHLEN], *p;
    if (!env_get("PROMPT", text, sizeof text)) copy(text, "$p$g", 5);
    for (p = text; *p; ++p) {
        if (*p != '$') { putch(*p); continue; }
        if (!*++p) break;
        switch (upper(*p)) {
        case 'P': current_directory(path, 0); put(path); break;
        case 'N': putch((char)('A' + (u8)dos(0x1900, 0, 0, 0))); break;
        case 'G': putch('>'); break;
        case 'L': putch('<'); break;
        case 'B': putch('|'); break;
        case 'Q': putch('='); break;
        case '$': putch('$'); break;
        case '_': put("\r\n"); break;
        case 'E': putch(27); break;
        case 'H': putch(8); break;
        case 'D': do_date("", 0); break;
        case 'T': do_date("", 1); break;
        case 'V': show_version(); break;
        }
    }
}
/* Runs batch files until the nesting is back at the given level. */
static void run_batches(int level)
{
    static char raw[LINE], text[LINE];  /* run() copies the line before it can nest */
    char *p;
    while (batch_level > level && !leaving) {
        if (broken) {
            broken = 0;
            if (confirm("\r\nTerminate batch job (Y/N)?")) { batch_level = level; break; }
        }
        if (!batch_line(raw)) { --batch_level; continue; }
        p = spaces(raw);
        if (*p == ':' || !*p) continue;
        expand(p, text);
        p = text;
        if (*p == '@') ++p;
        else if (echo_on) { put("\r\n"); show_prompt(); line(p); }
        run(p);
    }
}
static void do_goto(char *s)
{
    char text[LINE], *p;
    int i;
    if (!batch_level) return;
    s = skip(s);
    if (*s == ':') ++s;
    batches[batch_level - 1].pos = 0;
    while (batch_line(text)) {
        p = spaces(text);
        if (*p++ != ':') continue;
        p = spaces(p);
        for (i = 0; i < 8 && p[i] && !delimiter(p[i]) && upper(p[i]) == upper(s[i]); ++i) ;
        if (i && (i == 8 || ((!p[i] || delimiter(p[i])) && (!s[i] || delimiter(s[i]))))) return;
    }
    failed("Label not found");
    --batch_level;
}
static int word_is(char **s, const char *word)
{
    char *p = *s;
    while (*word && upper(*p) == *word) ++p, ++word;
    if (*word || (*p && !delimiter(*p))) return 0;
    *s = skip(p);
    return 1;
}
static void do_if(char *s)
{
    int negate = 0, yes;
    char path[PATHLEN], *a, *b;
    struct dta d;
    s = skip(s);
    if (word_is(&s, "NOT")) negate = 1;
    if (word_is(&s, "ERRORLEVEL")) yes = result >= parse_number(&s);
    else if (word_is(&s, "EXIST")) {
        argument(&s, path, PATHLEN, 0);
        yes = find_first(&d, path, 0);
        if (!yes && !wild(path)) {      /* devices such as NUL exist in every directory */
            char *l = leaf(path), first = *l;
            int h;
            *l = 0;
            h = l == path || is_directory(path) ? 0 : -1;
            if (!h && l - path > 1 && l[-1] != ':' && l[-2] != ':') {
                l[-1] = 0;
                if (!is_directory(path)) h = -1;
                l[-1] = '\\';
            }
            *l = first;
            if (!h) h = open_read(path);
            if (h >= 0) { yes = is_device(h); dos(0x3e00, h, 0, 0); }
        }
    } else {
        a = s;
        while (*s && !(blank(*s)) && !(s[0] == '=' && s[1] == '=')) ++s;
        b = s;
        s = spaces(s);
        if (s[0] != '=' || s[1] != '=') { failed("Syntax error"); return; }
        s = spaces(s + 2);
        yes = 1;
        while (a < b) { if (*a != *s || !*s) { yes = 0; break; } ++a; ++s; }
        if (yes && *s && !blank(*s)) yes = 0;
        while (*s && !blank(*s)) ++s;
    }
    if (yes != negate) run(skip(s));
}
static void for_item(const char *body, char variable, const char *value)
{
    char text[LINE], *t = text;
    const char *v;
    while (*body && t < text + LINE - 1) {
        if (body[0] == '%' && body[1] == variable) {
            for (v = value; *v && t < text + LINE - 1; ) *t++ = *v++;
            body += 2;
        } else *t++ = *body++;
    }
    *t = 0;
    if (batch_level && echo_on) { put("\r\n"); show_prompt(); line(text); }
    run(text);
}
static void do_for(char *s)
{
    char set[128], body[128], item[PATHLEN], found[PATHLEN], variable, *p;
    struct dta d;
    int n = 0, ok, level = batch_level;
    s = skip(s);
    if (*s != '%' || !s[1]) { failed("Syntax error"); return; }
    if (*++s == '%') ++s;
    variable = *s;
    s = skip(s + 1);
    if (!word_is(&s, "IN") || *s++ != '(') { failed("Syntax error"); return; }
    while (*s && *s != ')') { if (n < 127) set[n++] = *s; ++s; }
    set[n] = 0;
    if (*s) ++s;
    s = skip(s);
    if (!word_is(&s, "DO")) { failed("Syntax error"); return; }
    copy(body, s, 128);
    for (p = set; *(p = skip(p)) && !broken && !leaving && batch_level == level; ) {
        for (n = 0; *p && !delimiter(*p); ++p) if (n < PATHLEN - 14) item[n++] = *p;
        item[n] = 0;
        if (!wild(item)) { for_item(body, variable, item); continue; }
        for (ok = find_first(&d, item, 0); ok && !broken && !leaving; ok = find_next(&d)) {
            copy(found, item, PATHLEN);
            copy(leaf(found), d.name, 14);
            for_item(body, variable, found);
        }
    }
}

enum { C_NONE, C_REM, C_ECHO, C_CD, C_DIR, C_COPY, C_DEL, C_REN, C_TYPE, C_CLS, C_MD, C_RD, C_SET, C_PATH, C_PROMPT,
       C_VER, C_VOL, C_DATE, C_TIME, C_IGNORE, C_LH, C_EXIT, C_PAUSE, C_IF, C_FOR, C_GOTO, C_SHIFT, C_CALL };
struct name { char text[9]; u8 id; };
static const struct name names[] = {
    {"REM", C_REM}, {"ECHO", C_ECHO}, {"CD", C_CD}, {"CHDIR", C_CD}, {"DIR", C_DIR}, {"COPY", C_COPY}, {"DEL", C_DEL},
    {"ERASE", C_DEL}, {"REN", C_REN}, {"RENAME", C_REN}, {"TYPE", C_TYPE}, {"CLS", C_CLS}, {"MD", C_MD}, {"MKDIR", C_MD},
    {"RD", C_RD}, {"RMDIR", C_RD}, {"SET", C_SET}, {"PATH", C_PATH}, {"PROMPT", C_PROMPT}, {"VER", C_VER}, {"VOL", C_VOL},
    {"DATE", C_DATE}, {"TIME", C_TIME}, {"VERIFY", C_IGNORE}, {"BREAK", C_IGNORE}, {"CTTY", C_IGNORE}, {"LH", C_LH},
    {"LOADHIGH", C_LH}, {"EXIT", C_EXIT}, {"PAUSE", C_PAUSE}, {"IF", C_IF}, {"FOR", C_FOR}, {"GOTO", C_GOTO},
    {"SHIFT", C_SHIFT}, {"CALL", C_CALL}
};
static u8 internal(char **s)
{
    char *p = *s, word[10];
    int n = 0, i;
    while (upper(*p) >= 'A' && upper(*p) <= 'Z' && n < 9) word[n++] = *p++;
    word[n] = 0;
    for (i = 0; i < sizeof names / sizeof names[0]; ++i) {
        if (!same(word, names[i].text)) continue;
        if (*p && !delimiter(*p) && *p != '/' && *p != '\\' && *p != '.' && *p != ':') return 0;
        if (*p == '.' && names[i].id != C_ECHO && names[i].id != C_CD && names[i].id != C_DIR) return 0;
        *s = p;
        return names[i].id;
    }
    return 0;
}
/* A command without redirection. */
static void simple(char *s, int called)
{
    char name[PATHLEN], path[PATHLEN], *p, *end;
    int n, kind;
    u8 id;
    s = skip(s);
    while (*s == '@') s = skip(s + 1);
    if (!*s || *s == ':') return;
    end = s;
    id = internal(&s);
    p = skip(s);
    switch (id) {
    case C_REM: return;
    case C_ECHO:
        if (*s && !blank(*s)) { line(s + 1); return; }
        p = spaces(s);
        if (!*p) line(echo_on ? "ECHO is on" : "ECHO is off");
        else if (word_is(&p, "ON") && !*p) echo_on = 1;
        else if (word_is(&p, "OFF") && !*p) echo_on = 0;
        else if (*s) line(s + 1);
        return;
    case C_CD: directory(s, 0x3b00, "Invalid directory"); return;
    case C_MD: directory(s, 0x3900, "Unable to create directory"); return;
    case C_RD: directory(s, 0x3a00, "Invalid path, not directory,\r\nor directory not empty"); return;
    case C_DIR: do_dir(s); return;
    case C_COPY: do_copy(s); return;
    case C_DEL: do_del(s); return;
    case C_REN: do_ren(s); return;
    case C_TYPE: do_type(s); return;
    case C_CLS: do_cls(); return;
    case C_SET:
        if (!*p) { env_show(); return; }
        for (n = 0; p[n] && p[n] != '='; ++n) ;
        if (!p[n]) { failed("Syntax error"); return; }
        p[n] = 0;
        env_set(p, p + n + 1);
        return;
    case C_PATH:
        if (!*p && !has(s, ';')) {
            if (env_get("PATH", copy_buffer, 256) && copy_buffer[0]) { put("PATH="); line(copy_buffer); } else line("No Path");
        } else env_set("PATH", p);
        return;
    case C_PROMPT: env_set("PROMPT", p); return;
    case C_VER: show_version(); return;
    case C_VOL: put("\r\n"); show_volume(*p && p[1] == ':' ? upper(*p) : (char)('A' + (u8)dos(0x1900, 0, 0, 0))); return;
    case C_DATE: do_date(s, 0); return;
    case C_TIME: do_date(s, 1); return;
    case C_IGNORE: return;
    case C_LH: while (*p == '/') { while (*p && !delimiter(*p)) ++p; p = skip(p); } simple(p, called); return;
    case C_EXIT: leaving = 1; return;
    case C_PAUSE: pause("Press any key to continue . . ."); return;
    case C_IF: do_if(s); return;
    case C_FOR: do_for(s); return;
    case C_GOTO: do_goto(s); return;
    case C_SHIFT:
        if (batch_level) {
            char *a = batches[batch_level - 1].args, *b = skip(a);
            while (*b && !delimiter(*b)) ++b;
            b = skip(b);
            while ((*a++ = *b++) != 0) ;
        }
        return;
    case C_CALL: simple(p, 1); return;
    }
    s = end;
    for (n = 0; *s && !delimiter(*s) && *s != '/'; ++s) if (n < PATHLEN - 6) name[n++] = *s;
    name[n] = 0;
    if (n == 2 && name[1] == ':') {
        u8 drive = (u8)(upper(name[0]) - 'A');
        dos(0x0e00, 0, 0, drive);
        if ((u8)dos(0x1900, 0, 0, 0) != drive) failed("Invalid drive specification");
        return;
    }
    kind = n ? find_program(name, path) : 0;
    if (kind == 1) start_program(path, s);
    else if (kind == 2) {
        int level = batch_level;
        if (level && !called) level = --batch_level;    /* without CALL the new batch file replaces this one */
        enter_batch(path, name, s);
        if (called || !level) { run_batches(level); }
    } else failed("Bad command or file name");
}
/* Moves "<file", ">file" and ">>file" out of the text and applies them. */
static int redirect(char *text, int *saved_in, int *saved_out)
{
    char path[PATHLEN], *from = text, *to = text, kind;
    int n, h, add, quoted = 0;
    while (*from) {
        if (*from == '"') quoted = !quoted;
        if (quoted || (*from != '<' && *from != '>')) { *to++ = *from++; continue; }
        kind = *from++;
        add = kind == '>' && *from == '>';
        if (add) ++from;
        from = skip(from);
        for (n = 0; *from && !delimiter(*from) && *from != '<' && *from != '>'; ++from) if (n < PATHLEN - 1) path[n++] = *from;
        path[n] = 0;
        if (kind == '<') { h = open_read(path); }
        else {
            h = -1;
            if (add) {
                h = dos(0x3d02, 0, 0, (u16)path);
                if (R.carry) h = -1; else dos(0x4202, h, 0, 0);
            }
            if (h < 0) { h = dos(0x3c00, 0, 0, (u16)path); if (R.carry) h = -1; }
        }
        if (h < 0) { *to = 0; return 0; }
        n = kind == '>';
        if (n ? *saved_out < 0 : *saved_in < 0) {
            int s = dos(0x4500, n, 0, 0);
            if (n) *saved_out = s; else *saved_in = s;
        }
        dos(0x4600, h, n, 0);
        dos(0x3e00, h, 0, 0);
    }
    *to = 0;
    return 1;
}
static void restore(int saved, int handle)
{
    if (saved < 0) return;
    dos(0x4600, saved, handle, 0);
    dos(0x3e00, saved, 0, 0);
}
static void run(char *command)
{
    char text[LINE], *p, *next = 0;
    char file[PATHLEN];
    int saved_in = -1, saved_out = -1, quoted = 0;
    if (word_is(&command, "REM")) return;
    copy(text, command, LINE);
    for (p = text; *p; ++p) {
        if (*p == '"') quoted = !quoted;
        if (*p == '|' && !quoted) { *p = 0; next = p + 1; break; }
    }
    if (next) {                         /* DOS pipes run one program after the other through a file */
        if (!env_get("TEMP", file, PATHLEN - 14)) current_directory(file, 0);
        join(file, "CXPIPE0.$$$");
        file[length(file) - 5] = (char)('0' + pipe_level++);
        if (pipe_level > 9) { pipe_level = 0; failed("Too many pipes"); return; }
        append(text, " >", LINE);       /* next lives behind the terminator: run it from the original */
        next = command + (next - text);
        append(text, file, LINE);
        run(text);
        text[0] = '<'; text[1] = 0;     /* in front: the rest may be a pipe itself */
        append(text, file, LINE);
        append(text, " ", LINE);
        append(text, next, LINE);
        run(text);
        dos(0x4100, 0, 0, (u16)file);
        --pipe_level;
        return;
    }
    p = text;
    if (redirect(text, &saved_in, &saved_out)) simple(p, 0);
    else { restore(saved_out, 1); saved_out = -1; failed("File not found or access denied"); }
    restore(saved_in, 0);
    restore(saved_out, 1);
}
static void command(char *text)
{
    run(text);
    run_batches(0);
}

int main(void)
{
    char tail[130], *p = tail;
    int n, i, once = 0, keep = 0;
    psp_seg = get_cs();
    n = peek(psp_seg, 0x80);
    if (n > 127) n = 127;
    for (i = 0; i < n; ++i) tail[i] = peek(psp_seg, 0x81 + i);
    tail[n] = 0;
    for (i = 0; i < n; ++i) if (tail[i] == 13) tail[i] = 0;
    environment_init();
    for (p = skip(p); *p; p = skip(p)) {
        if (*p != '/') { while (*p && !delimiter(*p) && *p != '/') ++p; continue; }
        i = upper(p[1]);
        if (i == 'C' || i == 'K') { once = i == 'C'; keep = 1; p += 2; break; }
        if (*p) ++p;
        while (*p && !delimiter(*p) && *p != '/') ++p;
    }
    if (keep) command(p);
    if (once) return result;
    if (!keep) show_version();
    while (!leaving) {
        broken = 0;
        if (echo_on) { put("\r\n"); show_prompt(); }
        input[0] = 126;
        input[1] = 0;
        if (is_device(0)) {
            dos(0x0a00, 0, 0, (u16)input);     /* the emulator moves to the next line at Enter */
            input[2 + (u8)input[1]] = 0;
            if (broken) continue;
        } else {                        /* commands from a file: leave at its end */
            for (n = 0; dos(0x3f00, 0, 1, (u16)(input + 2 + n)) == 1 && input[2 + n] != 13 && input[2 + n] != 26; )
                if (input[2 + n] != 10 && n < 126) ++n;
            if (!R.ax && !n) break;
            input[2 + n] = 0;
            line(input + 2);
        }
        copy(tail, input + 2, 128);
        command(tail);
    }
    return result;
}
