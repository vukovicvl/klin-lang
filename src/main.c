// klinc
// Compiles the implemented Klin subset to x86-64 AT&T assembly. `as` and `ld`
// finish the job. Programs return main's result; legacy test sources return
// their last statement's value (the low 8 bits — test values are 0..255).
//
// Pipeline:  chars -> tokens -> tree -> assembly
//
// Implements numeric/bool expressions, pointers, aggregates, scoped locals,
// control flow, and INTEGER/SSE SysV calls. Each token and AST node carries
// {file,line,col,len}, so errors point at the source rather than emitted code.
//
// Memory: one arena, created in main, passed explicitly to allocating functions
// (Klin's own idiom). Freed once at the end. The sole exception is the
// open_memstream buffer, which glibc owns — see the NOTE in main.

// open_memstream is POSIX.1-2008, not ISO C11. Request it explicitly so the
// declaration is visible under -std=c11 -pedantic. Must precede all includes.
#define _POSIX_C_SOURCE 200809L

#include <stdio.h>
#include <stdlib.h>
#include <stdarg.h>
#include <string.h>
#include <ctype.h>
#include <limits.h>
#include <stdint.h>
#include <inttypes.h>
#include <math.h>

#include "klin.h"

typedef int Type;
typedef struct Module Module;
typedef struct Import Import;
enum { TY_I32, TY_BOOL, TY_VOID, TY_I8, TY_I16, TY_I64,
       TY_U8, TY_U16, TY_U32, TY_U64, TY_OS, TY_ARCH, TY_F32, TY_F64, PRIMITIVE_TYPES };

// ---- source, kept global so error_at can print the offending line ----------
static char       *src;        // whole file contents
static const char *src_file;   // its path, for span.file
static Arena      *ast_arena;  // source, tokens, and nodes share compilation lifetime

// ---- Span -----------------------------------------------------------------
// A half-open location: `len` bytes starting at (line, col), all 1-based. Every
// token and every AST node carries one, so any error can point at the exact
// text that caused it. `file` is here for forward-compatibility with modules
// (Phase 12); today there is only one source file.
typedef struct {
    const char *file;
    int         line;
    int         col;
    int         len;
    const char *source;
} Span;

struct Import {
    char *name;
    char *alias;
    Module *module;
    Span span;
    Import *next;
};

struct Module {
    char *name;
    char *path;
    char *source;
    int state;
    int token_start;
    int token_end;
    Import *imports;
    Module *next;
};

static Module *lex_module;
static Module *entry_module;
static Module *modules;

typedef struct SearchRoot SearchRoot;
struct SearchRoot {
    const char *path;
    SearchRoot *next;
};
static SearchRoot *search_roots;

// ---- errors ---------------------------------------------------------------
// Two tiers. error_at is for SOURCE diagnostics: it has a Span, so it prints
// file:line:col, the source line, and a caret underlining the span. fatal is for
// OPERATIONAL failures (bad CLI args, file I/O, OOM) that have no source
// location — a caret would be meaningless there, so they get a plain message.

static void print_caret(Span sp) {
    // Walk to the start of the offending line.
    const char *line_start = sp.source ? sp.source : src;
    int cur = 1;
    while (cur < sp.line && *line_start) {
        if (*line_start == '\n') cur++;
        line_start++;
    }
    // Find its end.
    const char *line_end = line_start;
    while (*line_end && *line_end != '\n') line_end++;

    // The source line, indented four spaces.
    fprintf(stderr, "    %.*s\n", (int)(line_end - line_start), line_start);

    // The caret line, same four-space indent. Echo tabs as tabs so the caret
    // stays aligned under proportional-tab terminals; everything else becomes a
    // space. Then '^' at the span start and '~' for the rest of its length.
    fprintf(stderr, "    ");
    for (int i = 0; i < sp.col - 1 && line_start + i < line_end; i++) {
        fputc(line_start[i] == '\t' ? '\t' : ' ', stderr);
    }
    fputc('^', stderr);
    for (int i = 1; i < sp.len; i++) fputc('~', stderr);
    fputc('\n', stderr);
}

static void error_at(Span sp, const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "klinc: %s:%d:%d: ", sp.file, sp.line, sp.col);
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    print_caret(sp);
    exit(1);
}

static void fatal(const char *fmt, ...) {
    va_list ap;
    va_start(ap, fmt);
    fprintf(stderr, "klinc: ");
    vfprintf(stderr, fmt, ap);
    fputc('\n', stderr);
    va_end(ap);
    exit(1);
}

// Bound active compiler recursion, independent of how many siblings a block
// has. The host stack also carries the compiler's own parameters and locals.
static int nesting;

static void enter_nesting(Span span) {
    if (nesting >= 1024) error_at(span, "compiler nesting limit exceeded");
    nesting++;
}

// ---- tokens ---------------------------------------------------------------
typedef enum {
    TK_NUM, TK_FLOAT, TK_IDENT,
    TK_PLUS, TK_MINUS, TK_STAR, TK_SLASH, TK_PERCENT,
    TK_SHL, TK_SHR,                   // << >>
    TK_AMP, TK_PIPE, TK_CARET,        // & | ^
    TK_TILDE,                         // ~ (unary)
    TK_COLONEQ, TK_ASSIGN,            // := =
    TK_LT, TK_GT, TK_LE, TK_GE, TK_EQ, TK_NE,
    TK_TRUE, TK_FALSE, TK_AND, TK_OR, TK_NOT, TK_RESERVED,
    TK_IF, TK_ELSE, TK_LBRACE, TK_RBRACE,
    TK_WHILE, TK_BREAK, TK_CONTINUE,
    TK_FOR, TK_IN, TK_RANGE,
    TK_ADD_ASSIGN, TK_SUB_ASSIGN, TK_MUL_ASSIGN, TK_DIV_ASSIGN, TK_MOD_ASSIGN,
    TK_FN, TK_RETURN, TK_COMMA, TK_COLON, TK_ARROW,
    TK_DEREF, TK_DOT, TK_LBRACKET, TK_RBRACKET,
    TK_STRUCT, TK_UNION, TK_SWITCH, TK_FAT_ARROW, TK_MODULE, TK_IMPORT, TK_PUB,
    TK_EXTERN, TK_EXPORT, TK_STRING,
    TK_CHAR, TK_CONFIG,
    TK_QUESTION, TK_BANG, TK_NOTHING, TK_ORELSE, TK_TRY, TK_OK, TK_DEFER,
    TK_LPAREN, TK_RPAREN,
    TK_NEWLINE,                       // statement terminator
    TK_EOF
} TokenKind;

typedef struct {
    TokenKind   kind;
    long        val;    // TK_STRING byte length
    uint64_t    number;
    Type        literal_type;
    int         suffixed;
    const char *text;   // TK_IDENT: points into src (not NUL-terminated there)
    Span        span;
    Module     *module;
    Module     *lookup_module;
} Token;

static Token *tokens;
static int token_capacity;
static int   ntokens;

static void push_token(TokenKind kind, long val, const char *text, Span span) {
    if (ntokens == token_capacity) {
        if (token_capacity > INT_MAX / 2) error_at(span, "too many tokens");
        int capacity = token_capacity ? token_capacity * 2 : 4096;
        Token *storage = arena_alloc(ast_arena, (size_t)capacity * sizeof(Token));
        if (ntokens) memcpy(storage, tokens, (size_t)ntokens * sizeof(Token));
        tokens = storage;
        token_capacity = capacity;
    }
    tokens[ntokens].kind = kind;
    tokens[ntokens].val  = val;
    tokens[ntokens].number = 0;
    tokens[ntokens].literal_type = TY_I32;
    tokens[ntokens].suffixed = 0;
    tokens[ntokens].text = text;
    tokens[ntokens].span = span;
    tokens[ntokens].module = lex_module;
    tokens[ntokens].lookup_module = lex_module;
    ntokens++;
}

// ---- lexer: characters -> tokens ------------------------------------------
static Span span_at(int line, int col, int len) {
    Span s = {.file = src_file, .line = line, .col = col, .len = len, .source = src};
    return s;
}

static int is_ident_start(int c) { return isalpha(c) || c == '_'; }
static int is_ident_char(int c)  { return isalnum(c) || c == '_'; }

static Import *find_import(Module *module, const Token *name) {
    if (!module || !name->text || name->kind == TK_STRING) return NULL;
    for (Import *import = module->imports; import; import = import->next)
        if ((int)strlen(import->alias) == name->span.len &&
            memcmp(import->alias, name->text, (size_t)name->span.len) == 0) return import;
    return NULL;
}

static Type integer_suffix(const char *text, int length, Span span) {
    static const struct { const char *name; Type type; } suffixes[] = {
        {"i8",TY_I8},{"i16",TY_I16},{"i32",TY_I32},{"i64",TY_I64},
        {"u8",TY_U8},{"u16",TY_U16},{"u32",TY_U32},{"u64",TY_U64}
    };
    for (size_t i = 0; i < sizeof(suffixes)/sizeof(suffixes[0]); i++)
        if ((int)strlen(suffixes[i].name) == length && memcmp(suffixes[i].name,text,(size_t)length) == 0)
            return suffixes[i].type;
    error_at(span, "unknown integer suffix");
    return TY_I32;
}

static int digit_value(int character) {
    if (character >= '0' && character <= '9') return character - '0';
    if (character >= 'a' && character <= 'f') return character - 'a' + 10;
    if (character >= 'A' && character <= 'F') return character - 'A' + 10;
    return -1;
}

static void scan_digits(char **cursor, int base, Span span) {
    char *start = *cursor;
    int previous = 0, count = 0;
    for (;;) {
        int digit = digit_value((unsigned char)**cursor);
        if (digit >= 0 && digit < base) { previous = 1; count++; (*cursor)++; continue; }
        if (**cursor != '_') break;
        int next = digit_value((unsigned char)(*cursor)[1]);
        if (!previous || next < 0 || next >= base) {
            span.col += (int)(*cursor - start);
            error_at(span, "invalid digit separator");
        }
        previous = 0;
        (*cursor)++;
    }
    if (!count) error_at(span, "expected digits in numeric literal");
}

static uint64_t integer_value(const char *start, const char *end, int base, Span span) {
    uint64_t value = 0;
    for (const char *cursor = start; cursor < end; cursor++) {
        if (*cursor == '_') continue;
        unsigned digit = (unsigned)digit_value((unsigned char)*cursor);
        if (value > (UINT64_MAX - digit) / (unsigned)base) error_at(span, "integer literal too large");
        value = value * (unsigned)base + digit;
    }
    return value;
}

static int scan_float_tail(char **cursor, Span span) {
    char *start = *cursor;
    int floating = 0;
    if (**cursor == '.' && isdigit((unsigned char)(*cursor)[1])) {
        (*cursor)++;
        Span digits = span;
        digits.col += (int)(*cursor - start);
        scan_digits(cursor, 10, digits);
        floating = 1;
    }
    if (**cursor == 'e' || **cursor == 'E') {
        (*cursor)++;
        if (**cursor == '+' || **cursor == '-') (*cursor)++;
        Span digits = span;
        digits.col += (int)(*cursor - start);
        scan_digits(cursor, 10, digits);
        floating = 1;
    }
    return floating;
}

static uint64_t floating_value(const char *start, const char *end, Type type, Span span) {
    char *text = arena_alloc(ast_arena, (size_t)(end - start) + 1);
    int length = 0;
    for (const char *cursor = start; cursor < end; cursor++)
        if (*cursor != '_') text[length++] = *cursor;
    text[length] = '\0';
    uint64_t bits = 0;
    if (type == TY_F32) {
        float value = strtof(text, NULL);
        uint32_t narrow;
        if (!isfinite(value)) error_at(span, "float literal out of range");
        memcpy(&narrow, &value, sizeof(narrow));
        bits = narrow;
    } else {
        double value = strtod(text, NULL);
        if (!isfinite(value)) error_at(span, "float literal out of range");
        memcpy(&bits, &value, sizeof(bits));
    }
    return bits;
}

static void lex_number(char **cursor, int line, int *column) {
    char *start = *cursor;
    int base = 10;
    if (start[0] == '0') {
        int prefix = tolower((unsigned char)start[1]);
        base = prefix == 'x' ? 16 : prefix == 'b' ? 2 : prefix == 'o' ? 8 : 10;
        if (base != 10) *cursor += 2;
    }
    char *digits = *cursor;
    scan_digits(cursor, base, span_at(line, *column + (int)(digits - start), 1));
    if (base != 10 && isdigit((unsigned char)**cursor))
        error_at(span_at(line, *column, (int)(*cursor - start + 1)), "digit out of range for base");
    int floating = base == 10 &&
        scan_float_tail(cursor, span_at(line, *column + (int)(*cursor - start), 1));
    char *suffix = *cursor;
    while (is_ident_char((unsigned char)**cursor)) (*cursor)++;
    Span span = span_at(line, *column, (int)(*cursor - start));
    Type type = floating ? TY_F64 : TY_I32;
    if (*cursor != suffix) {
        int length = (int)(*cursor - suffix);
        if (base == 10 && length == 3 && memcmp(suffix, "f32", 3) == 0) type = TY_F32;
        else if (base == 10 && length == 3 && memcmp(suffix, "f64", 3) == 0) type = TY_F64;
        else if (floating) error_at(span, "unknown float suffix");
        else type = integer_suffix(suffix, length, span);
    }
    floating = type == TY_F32 || type == TY_F64;
    push_token(floating ? TK_FLOAT : TK_NUM, 0, floating ? digits : NULL, span);
    tokens[ntokens-1].number = floating ? floating_value(digits, suffix, type, span) :
        integer_value(digits, suffix, base, span);
    tokens[ntokens-1].literal_type = type;
    tokens[ntokens-1].suffixed = *cursor != suffix;
    *column += span.len;
}

static TokenKind keyword_kind(const char *text, int length) {
    static const struct { const char *name; TokenKind kind; } keywords[] = {
        {"true", TK_TRUE}, {"false", TK_FALSE}, {"and", TK_AND},
        {"or", TK_OR}, {"not", TK_NOT},
        {"fn", TK_FN}, {"return", TK_RETURN}, {"if", TK_IF},
        {"else", TK_ELSE}, {"while", TK_WHILE}, {"for", TK_FOR},
        {"in", TK_IN}, {"break", TK_BREAK}, {"continue", TK_CONTINUE},
        {"switch", TK_SWITCH}, {"struct", TK_STRUCT}, {"union", TK_UNION},
        {"defer", TK_DEFER}, {"try", TK_TRY}, {"orelse", TK_ORELSE},
        {"module", TK_MODULE}, {"import", TK_IMPORT}, {"pub", TK_PUB},
        {"extern", TK_EXTERN}, {"export", TK_EXPORT},
        {"nothing", TK_NOTHING}, {"ok", TK_OK}, {"void", TK_RESERVED},
        {"i8", TK_RESERVED}, {"i16", TK_RESERVED}, {"i32", TK_RESERVED},
        {"i64", TK_RESERVED}, {"u8", TK_RESERVED}, {"u16", TK_RESERVED},
        {"u32", TK_RESERVED}, {"u64", TK_RESERVED}, {"f32", TK_RESERVED},
        {"f64", TK_RESERVED}, {"bool", TK_RESERVED}, {"str", TK_RESERVED}
    };
    for (size_t i = 0; i < sizeof(keywords) / sizeof(keywords[0]); i++) {
        if ((int)strlen(keywords[i].name) == length &&
            memcmp(keywords[i].name, text, (size_t)length) == 0) {
            return keywords[i].kind;
        }
    }
    return TK_IDENT;
}

static void lex_operator(char **cursor, int line, int *column) {
    static const struct { const char *text; TokenKind kind; } operators[] = {
        {"<<", TK_SHL}, {">>", TK_SHR}, {":=", TK_COLONEQ}, {"..", TK_RANGE},
        {"<=", TK_LE}, {">=", TK_GE}, {"==", TK_EQ}, {"!=", TK_NE},
        {"+=", TK_ADD_ASSIGN}, {"-=", TK_SUB_ASSIGN}, {"*=", TK_MUL_ASSIGN},
        {"/=", TK_DIV_ASSIGN}, {"%=", TK_MOD_ASSIGN}, {"->", TK_ARROW},
        {".*", TK_DEREF}, {"=>", TK_FAT_ARROW},
        {"+", TK_PLUS}, {"-", TK_MINUS}, {"*", TK_STAR}, {"/", TK_SLASH},
        {"%", TK_PERCENT}, {"&", TK_AMP}, {"|", TK_PIPE}, {"^", TK_CARET},
        {"~", TK_TILDE}, {"=", TK_ASSIGN}, {"(", TK_LPAREN},
        {")", TK_RPAREN}, {"<", TK_LT}, {">", TK_GT},
        {"{", TK_LBRACE}, {"}", TK_RBRACE}, {",", TK_COMMA}, {":", TK_COLON},
        {".", TK_DOT}, {"[", TK_LBRACKET}, {"]", TK_RBRACKET},
        {"?", TK_QUESTION}, {"!", TK_BANG}
    };
    for (size_t i = 0; i < sizeof(operators) / sizeof(operators[0]); i++) {
        size_t length = strlen(operators[i].text);
        if (strncmp(*cursor, operators[i].text, length) != 0) continue;
        push_token(operators[i].kind, 0, NULL, span_at(line, *column, (int)length));
        *cursor += length;
        *column += (int)length;
        return;
    }
    error_at(span_at(line, *column, 1), "invalid character '%c'", **cursor);
}

static int escaped_byte(char **cursor, Span span) {
    int character = (unsigned char)*(*cursor)++;
    switch (character) {
        case '0': return 0;
        case 'n': return '\n';
        case 'r': return '\r';
        case 't': return '\t';
        case '\\': return '\\';
        case '\'': return '\'';
        case '"': return '"';
        default: error_at(span, "unsupported character escape");
    }
    return 0;
}

static void lex_string(char **cursor, int line, int *column) {
    char *start = *cursor;
    char *end = start + 1;
    while (*end && *end != '"' && *end != '\n') {
        if (*end == '\\') {
            end++;
            if (!*end || *end == '\n') break;
        }
        end++;
    }
    Span span = span_at(line, *column, (int)(end - start + (*end == '"')));
    if (*end != '"') error_at(span, "unterminated string");
    char *bytes = arena_alloc(ast_arena, (size_t)span.len);
    char *read = start + 1;
    int length = 0;
    while (read < end) {
        int byte = (unsigned char)*read++;
        if (byte == '\\') byte = escaped_byte(&read, span);
        bytes[length++] = (char)byte;
    }
    *cursor = end + 1;
    *column += span.len;
    push_token(TK_STRING, length, bytes, span);
}

static void lex_character(char **cursor, int line, int *column) {
    char *start = (*cursor)++;
    Span span = span_at(line, *column, 1);
    if (!**cursor || **cursor == '\n' || **cursor == '\'') error_at(span, "expected one byte in character literal");
    int character = (unsigned char)*(*cursor)++;
    if (character == '\\') {
        if (!**cursor || **cursor == '\n') error_at(span, "unterminated character literal");
        character = escaped_byte(cursor, span);
    }
    if (**cursor != '\'') error_at(span, "character literal must contain one byte");
    (*cursor)++;
    span.len = (int)(*cursor - start);
    *column += span.len;
    push_token(TK_CHAR, 0, NULL, span);
    tokens[ntokens-1].number = (unsigned)character;
    tokens[ntokens-1].literal_type = TY_U8;
    tokens[ntokens-1].suffixed = 1;
}

static void lex_config(char **cursor, int line, int *column) {
    char *start = (*cursor)++;
    while (is_ident_char((unsigned char)**cursor)) (*cursor)++;
    int length = (int)(*cursor - start);
    static const char *names[] = {"@debug", "@os", "@arch"};
    Span span = span_at(line, *column, length);
    for (int i = 0; i < 3; i++) {
        if ((int)strlen(names[i]) != length || memcmp(start, names[i], (size_t)length) != 0) continue;
        push_token(TK_CONFIG, i, NULL, span);
        *column += length;
        return;
    }
    error_at(span, "unknown compile-time builtin");
}

static void lex_block_comment(char **cursor, int *line, int *column) {
    Span start = span_at(*line, *column, 2);
    *cursor += 2;
    *column += 2;
    while ((*cursor)[0] != '*' || (*cursor)[1] != '/') {
        if (!**cursor) error_at(start, "unterminated block comment");
        if (**cursor == '\n') {
            push_token(TK_NEWLINE, 0, NULL, span_at(*line, *column, 1));
            (*line)++;
            *column = 1;
        } else (*column)++;
        (*cursor)++;
    }
    *cursor += 2;
    *column += 2;
}

static void lex(void) {
    char *p = src;
    int line = 1, col = 1;

    while (*p) {
        // Newlines are significant: they terminate statements. Blank and
        // comment-only lines still emit one, which the parser skips as empty.
        if (*p == '\n') {
            push_token(TK_NEWLINE, 0, NULL, span_at(line, col, 1));
            p++; line++; col = 1;
            continue;
        }
        if (*p == ' ' || *p == '\t' || *p == '\r') { p++; col++; continue; }

        // // line comment — skip to end of line but NOT the newline, so the
        // newline is still emitted and still terminates the (empty) statement.
        if (p[0] == '/' && p[1] == '/') {
            while (*p && *p != '\n') { p++; col++; }
            continue;
        }
        if (p[0] == '/' && p[1] == '*') { lex_block_comment(&p, &line, &col); continue; }

        if (isdigit((unsigned char)*p)) {
            lex_number(&p, line, &col);
            continue;
        }
        if (*p == '"') { lex_string(&p, line, &col); continue; }
        if (*p == '\'') { lex_character(&p, line, &col); continue; }
        if (*p == '@') { lex_config(&p, line, &col); continue; }

        if (is_ident_start((unsigned char)*p)) {
            char *start = p;
            int start_col = col;
            while (is_ident_char((unsigned char)*p)) { p++; col++; }
            push_token(keyword_kind(start, col - start_col), 0, start,
                       span_at(line, start_col, col - start_col));
            continue;
        }

        lex_operator(&p, line, &col);
    }

    push_token(TK_EOF, 0, NULL, span_at(line, col, 0));
}

// ---- symbol table ---------------------------------------------------------
// Types have stable identities, independent of their physical size. Stack
// offsets are byte offsets so fields and arrays can use their actual layout.
typedef enum { TYPE_INTEGER, TYPE_BOOL, TYPE_VOID, TYPE_POINTER, TYPE_ARRAY, TYPE_STRUCT,
               TYPE_OPTIONAL_POINTER, TYPE_SLICE, TYPE_UNION, TYPE_PLATFORM, TYPE_FLOAT } TypeKind;

typedef struct Field Field;
typedef struct Variant Variant;
typedef struct {
    TypeKind kind;
    int size;
    int alignment;
    int zeroable;
    int signed_integer;
    int state;
    Type element;
    int length;
    Token *name;
    Field *fields;
    int body_start;
    Variant *variants;
    int variant_count;
    int payload_offset;
    Type tag_type;
    int optional;
    Type error_type;
    int public;
} TypeInfo;

struct Field {
    Token *name;
    Type type;
    int offset;
    Field *next;
};

struct Variant {
    Token *name;
    Type type;
    int tag;
    Variant *next;
};

#define MAX_TYPES 1024
static TypeInfo types[MAX_TYPES] = {
    {.kind = TYPE_INTEGER, .size = 4, .alignment = 4, .zeroable = 1, .state = 2, .signed_integer = 1},
    {.kind = TYPE_BOOL, .size = 1, .alignment = 1, .zeroable = 1, .state = 2},
    {.kind = TYPE_VOID, .alignment = 1, .state = 2},
    {.kind = TYPE_INTEGER, .size = 1, .alignment = 1, .zeroable = 1, .state = 2, .signed_integer = 1},
    {.kind = TYPE_INTEGER, .size = 2, .alignment = 2, .zeroable = 1, .state = 2, .signed_integer = 1},
    {.kind = TYPE_INTEGER, .size = 8, .alignment = 8, .zeroable = 1, .state = 2, .signed_integer = 1},
    {.kind = TYPE_INTEGER, .size = 1, .alignment = 1, .zeroable = 1, .state = 2},
    {.kind = TYPE_INTEGER, .size = 2, .alignment = 2, .zeroable = 1, .state = 2},
    {.kind = TYPE_INTEGER, .size = 4, .alignment = 4, .zeroable = 1, .state = 2},
    {.kind = TYPE_INTEGER, .size = 8, .alignment = 8, .zeroable = 1, .state = 2},
    {.kind = TYPE_PLATFORM, .size = 4, .alignment = 4, .zeroable = 1, .state = 2},
    {.kind = TYPE_PLATFORM, .size = 4, .alignment = 4, .zeroable = 1, .state = 2},
    {.kind = TYPE_FLOAT, .size = 4, .alignment = 4, .zeroable = 1, .state = 2},
    {.kind = TYPE_FLOAT, .size = 8, .alignment = 8, .zeroable = 1, .state = 2}
};
static int ntypes = PRIMITIVE_TYPES;

static Type slice_type(Type element, Span span);

static Type builtin_type(const Token *token) {
    static const char *names[PRIMITIVE_TYPES] = {
        "i32","bool","void","i8","i16","i64","u8","u16","u32","u64",NULL,NULL,"f32","f64"
    };
    if (token->kind != TK_RESERVED) return -1;
    if (token->span.len == 3 && memcmp(token->text, "str", 3) == 0)
        return slice_type(TY_U8, token->span);
    for (int i = 0; i < PRIMITIVE_TYPES; i++)
        if (names[i] && (int)strlen(names[i]) == token->span.len &&
            memcmp(names[i],token->text,(size_t)token->span.len) == 0) return i;
    return -1;
}

static int integer_type(Type type) {
    return types[type].kind == TYPE_INTEGER;
}

static int float_type(Type type) {
    return types[type].kind == TYPE_FLOAT;
}

static int numeric_type(Type type) {
    return integer_type(type) || float_type(type) || type == TY_BOOL;
}

static uint64_t integer_limit(Type type, int magnitude) {
    int bits = types[type].size * 8;
    if (types[type].signed_integer) return (UINT64_C(1) << (bits-1)) - (magnitude ? 0 : 1);
    return bits == 64 ? UINT64_MAX : (UINT64_C(1) << bits) - 1;
}

static int same_name(const Token *left, const Token *right) {
    return left->span.len == right->span.len &&
           memcmp(left->text, right->text, (size_t)left->span.len) == 0;
}

static Type named_type(const Token *name) {
    for (int i = 3; i < ntypes; i++)
        if (types[i].name && types[i].name->module == name->lookup_module && same_name(types[i].name, name)) {
            if (name->module != name->lookup_module && !types[i].public)
                error_at(name->span, "private type '%.*s'", name->span.len, name->text);
            return i;
        }
    return -1;
}

static int aggregate_type(Type type) {
    return types[type].kind == TYPE_STRUCT || types[type].kind == TYPE_ARRAY ||
           types[type].kind == TYPE_SLICE || types[type].kind == TYPE_UNION;
}

static int sequence_type(Type type) {
    return types[type].kind == TYPE_ARRAY || types[type].kind == TYPE_SLICE;
}

static Field *find_field(Type type, const Token *name) {
    for (Field *field = types[type].fields; field; field = field->next)
        if (same_name(field->name, name)) return field;
    return NULL;
}

static Variant *find_variant(Type type, const Token *name) {
    for (Variant *variant = types[type].variants; variant; variant = variant->next)
        if (same_name(variant->name, name)) return variant;
    return NULL;
}

static void finish_type(Type type, Span span);
static void finish_result_variants(Type type, Span span);

static void finish_union(Type type, Span span) {
    TypeInfo *info = &types[type];
    if (info->error_type && !info->variants) finish_result_variants(type, span);
    if (!info->variants) error_at(span, "union requires at least one variant");
    int payload_size = 0;
    int alignment = 1;
    for (Variant *variant = info->variants; variant; variant = variant->next) {
        finish_type(variant->type, variant->name->span);
        TypeInfo *payload = &types[variant->type];
        if (payload->size > payload_size) payload_size = payload->size;
        if (payload->alignment > alignment) alignment = payload->alignment;
    }
    info->tag_type = info->variant_count <= 256 ? TY_U8 :
                     info->variant_count <= 65536 ? TY_U16 : TY_U32;
    int tag_size = types[info->tag_type].size;
    info->payload_offset = (tag_size + alignment - 1) & -alignment;
    if (payload_size > INT_MAX - 32 - info->payload_offset) error_at(span, "type too large");
    info->alignment = alignment > tag_size ? alignment : tag_size;
    info->size = (info->payload_offset + payload_size + info->alignment - 1) & -info->alignment;
    Type first = info->variants->type;
    info->zeroable = first == TY_VOID || types[first].zeroable;
    info->state = 2;
}

static void finish_type(Type type, Span span) {
    TypeInfo *info = &types[type];
    if (info->state == 2) return;
    if (info->state == 1) error_at(span, "recursive by-value type");
    info->state = 1;
    if (info->kind == TYPE_UNION) { finish_union(type, span); return; }
    if (info->kind == TYPE_ARRAY) {
        finish_type(info->element, span);
        TypeInfo *element = &types[info->element];
        if (info->length && element->size > (INT_MAX - 32) / info->length)
            error_at(span, "type too large");
        info->size = element->size * info->length;
        info->alignment = element->alignment;
        info->zeroable = !info->length || element->zeroable;
        info->state = 2;
        return;
    }
    info->size = 0;
    info->alignment = 1;
    info->zeroable = 1;
    for (Field *field = info->fields; field; field = field->next) {
        finish_type(field->type, field->name->span);
        TypeInfo *member = &types[field->type];
        if (member->size > INT_MAX - 32 - info->size)
            error_at(field->name->span, "type too large");
        field->offset = (info->size + member->alignment - 1) & -member->alignment;
        info->size = field->offset + member->size;
        if (member->alignment > info->alignment) info->alignment = member->alignment;
        if (!member->zeroable) info->zeroable = 0;
    }
    info->size = (info->size + info->alignment - 1) & -info->alignment;
    info->state = 2;
}

static Type array_type(Type element, int length, Span span) {
    if (element == TY_VOID) error_at(span, "array element cannot be void");
    for (int i = 3; i < ntypes; i++) {
        if (types[i].kind == TYPE_ARRAY && types[i].element == element && types[i].length == length)
            return i;
    }
    if (ntypes == MAX_TYPES) error_at(span, "too many types");
    Type type = ntypes++;
    types[type] = (TypeInfo){.kind = TYPE_ARRAY, .element = element, .length = length};
    if (types[element].state == 2) finish_type(type, span);
    return type;
}

static Type pointer_type(Type element, Span span) {
    for (int i = 3; i < ntypes; i++)
        if (types[i].kind == TYPE_POINTER && types[i].element == element) return i;
    if (ntypes == MAX_TYPES) error_at(span, "too many types");
    Type type = ntypes++;
    types[type] = (TypeInfo){.kind = TYPE_POINTER, .size = 8, .alignment = 8,
                            .state = 2, .element = element};
    return type;
}

static Type slice_type(Type element, Span span) {
    if (element == TY_VOID) error_at(span, "slice element cannot be void");
    for (int i = PRIMITIVE_TYPES; i < ntypes; i++)
        if (types[i].kind == TYPE_SLICE && types[i].element == element) return i;
    if (ntypes == MAX_TYPES) error_at(span, "too many types");
    Type type = ntypes++;
    types[type] = (TypeInfo){.kind = TYPE_SLICE, .size = 16, .alignment = 8,
                            .state = 2, .element = element};
    return type;
}

static int optional_pointer(Type type) {
    return types[type].kind == TYPE_OPTIONAL_POINTER;
}

static int is_optional(Type type) {
    return optional_pointer(type) || types[type].optional;
}

static int is_error_result(Type type) {
    return types[type].error_type != 0;
}

static int must_use(Type type) {
    return is_optional(type) || is_error_result(type);
}

static void optional_variants(Type type, Type payload, Span span) {
    static const char *names[] = {"nothing", "has"};
    Variant **tail = &types[type].variants;
    for (int i = 0; i < 2; i++) {
        Token *name = arena_alloc(ast_arena, sizeof(Token));
        *name = (Token){.kind = i ? TK_IDENT : TK_NOTHING, .text = names[i], .span = span};
        name->span.len = (int)strlen(names[i]);
        Variant *variant = arena_alloc(ast_arena, sizeof(Variant));
        *variant = (Variant){.name = name, .type = i ? payload : TY_VOID, .tag = i};
        *tail = variant;
        tail = &variant->next;
    }
    types[type].variant_count = 2;
}

static Type optional_type(Type payload, Span span) {
    for (int i = PRIMITIVE_TYPES; i < ntypes; i++)
        if (is_optional(i) && types[i].element == payload) return i;
    if (ntypes == MAX_TYPES) error_at(span, "too many types");
    Type type = ntypes++;
    if (types[payload].kind == TYPE_POINTER)
        types[type] = (TypeInfo){.kind = TYPE_OPTIONAL_POINTER, .size = 8, .alignment = 8,
                                .zeroable = 1, .state = 2, .element = payload};
    else types[type] = (TypeInfo){.kind = TYPE_UNION, .optional = 1, .element = payload};
    optional_variants(type, payload, span);
    if (!optional_pointer(type) && types[payload].state == 2) finish_type(type, span);
    return type;
}

static void finish_result_variants(Type type, Span span) {
    Type error = types[type].error_type;
    finish_type(error, span);
    Token probe = {.text = "ok", .span = span};
    probe.span.len = 2;
    if (find_variant(error, &probe)) error_at(span, "error union cannot declare an ok variant");
    Token *name = arena_alloc(ast_arena, sizeof(Token));
    *name = (Token){.kind = TK_OK, .text = "ok", .span = span};
    name->span.len = 2;
    Variant *success = arena_alloc(ast_arena, sizeof(Variant));
    *success = (Variant){.name = name, .type = types[type].element};
    types[type].variants = success;
    Variant **tail = &success->next;
    int tag = 1;
    for (Variant *source = types[error].variants; source; source = source->next) {
        Variant *variant = arena_alloc(ast_arena, sizeof(Variant));
        *variant = (Variant){.name = source->name, .type = source->type, .tag = tag++};
        *tail = variant;
        tail = &variant->next;
    }
    types[type].variant_count = tag;
}

static Type result_type(Type payload, Type error, Span span) {
    if (types[error].kind != TYPE_UNION || !types[error].name || is_optional(error) || is_error_result(error))
        error_at(span, "error type must be a named union");
    for (int i = PRIMITIVE_TYPES; i < ntypes; i++)
        if (types[i].element == payload && types[i].error_type == error) return i;
    if (ntypes == MAX_TYPES) error_at(span, "too many types");
    Type type = ntypes++;
    types[type] = (TypeInfo){.kind = TYPE_UNION, .element = payload, .error_type = error};
    if (types[payload].state == 2 && types[error].state == 2) finish_type(type, span);
    return type;
}

typedef struct Node Node;
typedef struct Cleanup Cleanup;
typedef struct CleanupScope CleanupScope;
typedef struct Parameter Parameter;
struct Parameter {
    Token *name;
    Type type;
    int slot;
    int register_index;
    int registers[2];
    int stack_offset;
    Parameter *next;
};

typedef struct Function Function;
struct Function {
    Token *name;
    Type result;
    Parameter *parameters;
    int parameter_count;
    int body_start;
    int frame_slots;
    int identifier;
    int stack_bytes;
    int return_slot;
    int external;
    int exported;
    int public;
    Node *body;
    Function *next;
};

static Function *functions;
static Function *current_function;
static int library_mode;
static int declaration_mode;
static int c_runtime;
static int release_mode;

static Function *find_function(const Token *name) {
    for (Function *function = functions; function; function = function->next) {
        if (function->name->module == name->lookup_module && same_name(function->name, name)) {
            if (name->module != name->lookup_module && !function->public)
                error_at(name->span, "private function '%.*s'", name->span.len, name->text);
            return function;
        }
    }
    return NULL;
}

static int is_entry_main(Function *function) {
    return function->name->module == entry_module && function->name->span.len == 4 &&
           memcmp(function->name->text, "main", 4) == 0;
}

typedef struct {
    char *name;   // arena-owned, NUL-terminated
    Span  span;   // where it was declared (for good "redeclaration" messages)
    int   slot;
    int   offset;
    Type  type;
} Sym;

#define MAX_SYMS 1024
static Sym syms[MAX_SYMS];
static int nsyms;
static int frame_used;
static int peak_bytes;

static char *arena_strndup(const char *s, int len) {
    char *p = arena_alloc(ast_arena, (size_t)len + 1);
    memcpy(p, s, (size_t)len);
    p[len] = '\0';
    return p;
}

static int reserve_storage(Type type, Span span) {
    int size = types[type].size;
    int alignment = types[type].alignment;
    if (size == 0) size = 1;
    if (size > INT_MAX - 32 - frame_used)
        error_at(span, "stack frame too large");
    frame_used = (frame_used + size + alignment - 1) & -alignment;
    if (frame_used > peak_bytes) peak_bytes = frame_used;
    return frame_used;
}

// Find a variable by an identifier token's text. Returns its index or -1.
static int sym_find(const Token *id) {
    for (int i = 0; i < nsyms; i++) {
        if (syms[i].name && (int)strlen(syms[i].name) == id->span.len &&
            memcmp(syms[i].name, id->text, (size_t)id->span.len) == 0) {
            return i;
        }
    }
    return -1;
}

// Declare a new variable. Errors (pointing at the new name) if it already
// exists in scope — this is what makes `:=` on an existing name a mistake.
static int sym_declare(const Token *id, Type type) {
    if (id->span.len == 1 && id->text[0] == '_') error_at(id->span, "discard name cannot be declared");
    if (named_type(id) >= 0) error_at(id->span, "reserved type name");
    if (find_import(id->module, id)) error_at(id->span, "reserved module alias");
    if (sym_find(id) >= 0) {
        error_at(id->span, "redeclaration of '%.*s'", id->span.len, id->text);
    }
    if (nsyms >= MAX_SYMS) error_at(id->span, "too many variables");
    syms[nsyms].name = arena_strndup(id->text, id->span.len);
    syms[nsyms].span = id->span;
    syms[nsyms].slot = nsyms;
    syms[nsyms].type = type;
    syms[nsyms].offset = reserve_storage(type, id->span);
    return nsyms++;
}

static int anonymous_slot(Type type, Span span) {
    if (nsyms >= MAX_SYMS) error_at(span, "too many variables");
    syms[nsyms].name = NULL;
    syms[nsyms].type = type;
    syms[nsyms].slot = nsyms;
    syms[nsyms].offset = reserve_storage(type, span);
    return nsyms++;
}

// ---- AST ------------------------------------------------------------------
typedef enum {
    ND_NUM,                                   // val
    ND_VAR,                                   // slot (read a variable)
    ND_ASSIGN,                                // slot + rhs (both := and =; they
                                              //   differ only in the symbol-table
                                              //   check at parse time, not codegen)
    ND_ADD, ND_SUB, ND_MUL, ND_DIV, ND_MOD,   // lhs, rhs
    ND_SHL, ND_SHR,
    ND_AND, ND_OR, ND_XOR,
    ND_NEG, ND_NOT, ND_LOGNOT,                 // lhs only
    ND_LT, ND_GT, ND_LE, ND_GE, ND_EQ, ND_NE,
    ND_LOGAND, ND_LOGOR, ND_BLOCK, ND_IF, ND_WHILE, ND_BREAK, ND_CONTINUE,
    ND_CALL, ND_RETURN, ND_ADDRESS, ND_DEREF, ND_COMPOUND,
    ND_FIELD, ND_LITERAL, ND_INITIALIZER, ND_INDEX, ND_LENGTH, ND_ARRAY_PTR, ND_ARGUMENT, ND_CAST,
    ND_ORELSE, ND_UNWRAP, ND_DISCARD, ND_SLICE, ND_STRING, ND_SWITCH, ND_CASE,
    ND_NOTHING, ND_OPTIONAL_TEST, ND_ERROR_CAST, ND_TRY, ND_HANDLE, ND_DEFER, ND_TAGGED, ND_CONFIG
} NodeKind;

struct Node {
    NodeKind kind;
    Type     type;
    Span     span;
    long     val;    // ND_NUM
    uint64_t number;
    int      slot;   // ND_VAR, ND_ASSIGN
    Node    *lhs;
    Node    *rhs;
    Node    *next;   // next statement in the program (statement list)
    Node    *alternative;
    Function *function;
    Field *member;
    Token *literal;
    Node *literal_next;
    Variant *variant;
    Cleanup *cleanup;
};

struct Cleanup {
    Node *call;
    Cleanup *next;
};

struct CleanupScope {
    CleanupScope *parent;
    Cleanup *defers;
};

static CleanupScope *current_scope;
static CleanupScope *loop_boundary;

static Node *string_literals;
static int next_string;

static Node *new_node(NodeKind kind, Span span) {
    Node *n = arena_alloc(ast_arena, sizeof(Node));
    n->kind = kind;
    n->type = TY_I32;
    n->span = span;
    n->val  = 0;
    n->number = 0;
    n->slot = 0;
    n->lhs  = NULL;
    n->rhs  = NULL;
    n->next = NULL;
    n->alternative = NULL;
    n->function = NULL;
    n->member = NULL;
    n->literal = NULL;
    n->literal_next = NULL;
    n->variant = NULL;
    n->cleanup = NULL;
    return n;
}

static Cleanup *capture_cleanup(CleanupScope *limit) {
    Cleanup *head = NULL;
    Cleanup **tail = &head;
    for (CleanupScope *scope = current_scope; scope != limit; scope = scope->parent) {
        for (Cleanup *defer = scope->defers; defer; defer = defer->next) {
            Cleanup *copy = arena_alloc(ast_arena, sizeof(Cleanup));
            *copy = (Cleanup){.call = defer->call};
            *tail = copy;
            tail = &copy->next;
        }
    }
    return head;
}

static void finish_return(Node *node) {
    node->cleanup = capture_cleanup(NULL);
    if (node->cleanup && node->function->result != TY_VOID)
        node->slot = reserve_storage(node->function->result, node->span);
}

// ---- parser: tokens -> tree (Pratt / precedence climbing) ------------------
static int pos;   // index into tokens[]

static Token *peek(void)     { return &tokens[pos]; }
static Token *peek2(void)    { return &tokens[pos + 1]; }  // one-token lookahead
static Token *advance(void)  { return &tokens[pos++]; }

static void skip_newlines(void) {
    while (peek()->kind == TK_NEWLINE) advance();
}

static Token *expect(TokenKind kind, const char *description) {
    Token *token = peek();
    if (token->kind != kind) error_at(token->span, "expected %s", description);
    return advance();
}

static Token *qualified_member(Token *alias) {
    Import *import = find_import(alias->module, alias);
    if (!import || peek()->kind != TK_DOT) return NULL;
    advance();
    Token *original = expect(TK_IDENT, "module member name");
    Token *member = arena_alloc(ast_arena, sizeof(Token));
    *member = *original;
    member->lookup_module = import->module;
    return member;
}

// Combine two spans into one covering both (for binary-node spans).
static Span span_join(Span a, Span b) {
    // Same-line spans: cover start of a to end of b. Cross-line: just use a's
    // start; good enough for a caret that points at the operator's left edge.
    Span s = a;
    if (a.line == b.line) s.len = (b.col + b.len) - a.col;
    return s;
}

static int infix_bp(TokenKind k) {
    switch (k) {
        case TK_STAR: case TK_SLASH: case TK_PERCENT: return 30;
        case TK_PLUS: case TK_MINUS:                  return 20;
        case TK_SHL:  case TK_SHR:                    return 15;
        case TK_AMP:  case TK_PIPE: case TK_CARET:    return 10;
        case TK_LT: case TK_GT: case TK_LE: case TK_GE: return 8;
        case TK_EQ: case TK_NE:                       return 6;
        case TK_AND:                                 return 4;
        case TK_OR:                                  return 2;
        case TK_ORELSE:                              return 1;
        default:                                      return 0;
    }
}

static NodeKind infix_node_kind(TokenKind k) {
    switch (k) {
        case TK_PLUS:    return ND_ADD;
        case TK_MINUS:   return ND_SUB;
        case TK_STAR:    return ND_MUL;
        case TK_SLASH:   return ND_DIV;
        case TK_PERCENT: return ND_MOD;
        case TK_SHL:     return ND_SHL;
        case TK_SHR:     return ND_SHR;
        case TK_AMP:     return ND_AND;
        case TK_PIPE:    return ND_OR;
        case TK_CARET:   return ND_XOR;
        case TK_LT:      return ND_LT;
        case TK_GT:      return ND_GT;
        case TK_LE:      return ND_LE;
        case TK_GE:      return ND_GE;
        case TK_EQ:      return ND_EQ;
        case TK_NE:      return ND_NE;
        case TK_AND:     return ND_LOGAND;
        case TK_OR:      return ND_LOGOR;
        case TK_ORELSE:  return ND_ORELSE;
        default:         return ND_NUM;  // unreachable; guarded by infix_bp
    }
}

static Node *parse_expr(int min_bp);
static Type parse_type(void);
static Type parse_type_suffix(Type type);
static Node *parse_error_handler(Node *source, Span span);
static int always_exits(Node *node);
static Type expected_literal = -1;

static Type expected_payload(void) {
    return expected_literal >= 0 && (is_optional(expected_literal) || is_error_result(expected_literal)) ?
           types[expected_literal].element : expected_literal;
}

static Node *parse_expected(Type type) {
    Type saved = expected_literal;
    expected_literal = type;
    Node *node = parse_expr(0);
    expected_literal = saved;
    return node;
}

static Type number_type(const Token *token) {
    Type expected = expected_payload();
    if (!token->suffixed && expected >= 0 &&
        ((token->kind == TK_FLOAT && float_type(expected)) ||
         (token->kind != TK_FLOAT && integer_type(expected)))) return expected;
    return token->literal_type;
}

static Node *number_node(Token *token) {
    Type type = number_type(token);
    if (integer_type(type) && token->number > integer_limit(type, 0))
        error_at(token->span, "integer literal too large");
    Node *node = new_node(ND_NUM, token->span);
    node->type = type;
    node->number = type != token->literal_type && float_type(type) ?
        floating_value(token->text, token->text + token->span.len, type, token->span) : token->number;
    return node;
}

static Node *variable_node(int slot, Span span) {
    Node *node = new_node(ND_VAR, span);
    node->slot = syms[slot].offset;
    node->type = syms[slot].type;
    return node;
}

static int is_lvalue(Node *node) {
    while (node->kind == ND_FIELD || node->kind == ND_INDEX) {
        if (node->kind == ND_INDEX && types[node->lhs->type].kind == TYPE_SLICE) return 1;
        node = node->lhs;
    }
    return node->kind == ND_VAR || node->kind == ND_DEREF;
}

static Node *store_node(Node *target, Node *value, Span span) {
    if (!is_lvalue(target)) error_at(span, "assignment requires an addressable value");
    if (value->type == TY_VOID) error_at(span, "cannot assign void");
    if (target->type != value->type)
        error_at(span, "cannot assign a value of a different type");
    Node *node = new_node(ND_ASSIGN, span);
    node->lhs = target;
    node->rhs = value;
    node->type = value->type;
    return node;
}

static Node *assignment_node(int slot, Node *value, Span span) {
    return store_node(variable_node(slot, span), value, span);
}

static void require_type(Node *node, Type type) {
    if (node->type != type) {
        error_at(node->span, "operator requires %s operands",
                 type == TY_BOOL ? "bool" : "i32");
    }
}

static void require_integer(Node *node) {
    if (!integer_type(node->type)) error_at(node->span, "operator requires i32 or other integer operands");
}

static Node *parse_unary(Token *token) {
    if (token->kind == TK_MINUS && peek()->kind == TK_NUM) {
        Type type = number_type(peek());
        if (types[type].signed_integer && peek()->number == integer_limit(type, 1)) {
            Token *number = advance();
            Node *node = new_node(ND_NUM, span_join(token->span, number->span));
            node->number = UINT64_C(0) - number->number;
            node->type = type;
            return node;
        }
    }
    Node *operand = parse_expr(31);
    if (token->kind == TK_AMP) {
        if (!is_lvalue(operand)) error_at(token->span, "address-of requires an addressable value");
        Node *node = new_node(ND_ADDRESS, token->span);
        node->lhs = operand;
        node->type = pointer_type(operand->type, token->span);
        return node;
    }
    Type type = operand->type;
    if (token->kind == TK_NOT) require_type(operand, TY_BOOL);
    else if (token->kind != TK_MINUS || !float_type(type)) require_integer(operand);
    NodeKind kind = token->kind == TK_NOT ? ND_LOGNOT :
                    token->kind == TK_MINUS ? ND_NEG : ND_NOT;
    Node *node = new_node(kind, token->span);
    node->lhs = operand;
    node->type = type;
    return node;
}

static Node *tagged_literal(Type type, unsigned tag_value, Node *operand, Span span) {
    Node *node = new_node(ND_TAGGED, span);
    node->type = type;
    node->slot = reserve_storage(type, span);
    node->val = tag_value;
    node->lhs = operand;
    return node;
}

static Node *optional_cast(Type type, Node *operand, Span span) {
    if (operand->type == type) return operand;
    if (operand->type != types[type].element) error_at(span, "optional payload type mismatch");
    return tagged_literal(type, 1, operand, span);
}

static Node *error_conversion(Type type, Node *operand, Span span) {
    Node *node = new_node(ND_ERROR_CAST, span);
    node->type = type;
    node->lhs = operand;
    node->slot = reserve_storage(type, span);
    node->val = is_error_result(type) ? (is_error_result(operand->type) ? 0 : 1) : -1;
    return node;
}

static Node *result_cast(Type type, Node *operand, Span span) {
    if (operand->type == type) return operand;
    if (operand->type == types[type].error_type) return error_conversion(type, operand, span);
    if (operand->type != types[type].element) error_at(span, "result payload or error type mismatch");
    return tagged_literal(type, 0, operand, span);
}

static Node *parse_cast(Type type, Span span) {
    advance();
    Node *operand = parse_expected(must_use(type) ? type : -1);
    expect(TK_RPAREN, "')'");
    if (is_error_result(type)) return result_cast(type, operand, span);
    if (types[type].optional) return optional_cast(type, operand, span);
    int source_pointer = types[operand->type].kind == TYPE_POINTER;
    int target_pointer = types[type].kind == TYPE_POINTER;
    if (target_pointer && optional_pointer(operand->type))
        error_at(span, "optional pointer must be checked before cast");
    if (types[operand->type].optional) error_at(span, "optional value must be checked before cast");
    if (is_error_result(operand->type)) error_at(span, "error result must be handled before cast");
    int pointer_cast = (target_pointer && source_pointer) ||
        (optional_pointer(type) && (source_pointer || optional_pointer(operand->type)));
    if (!pointer_cast && (!numeric_type(type) || !numeric_type(operand->type)))
        error_at(span, "unsupported explicit cast");
    Node *node = new_node(ND_CAST, span);
    node->lhs = operand;
    node->type = type;
    return node;
}

static Node *parse_call(Token *name) {
    Function *function = find_function(name);
    if (!function) error_at(name->span, "unknown function '%.*s'", name->span.len, name->text);
    Node *node = new_node(ND_CALL, name->span);
    node->type = function->result;
    node->function = function;
    if (aggregate_type(node->type)) node->slot = reserve_storage(node->type, name->span);
    advance();
    Node **tail = &node->lhs;
    Parameter *parameter = function->parameters;
    while (peek()->kind != TK_RPAREN) {
        if (!parameter) error_at(name->span, "wrong number of arguments");
        Node *argument = parse_expected(parameter->type);
        if (argument->type != parameter->type)
            error_at(argument->span, "argument type mismatch");
        Node *snapshot = new_node(ND_ARGUMENT, argument->span);
        snapshot->lhs = argument;
        snapshot->type = argument->type;
        snapshot->slot = reserve_storage(argument->type, argument->span);
        *tail = snapshot;
        tail = &snapshot->next;
        parameter = parameter->next;
        if (peek()->kind != TK_COMMA) break;
        advance();
    }
    expect(TK_RPAREN, "')'");
    if (parameter) error_at(name->span, "wrong number of arguments");
    return node;
}

static Node *parse_struct_literal(Type type, Span span) {
    advance();
    Node *node = new_node(ND_LITERAL, span);
    node->type = type;
    node->slot = reserve_storage(type, span);
    Node **tail = &node->lhs;
    int count = 0;
    skip_newlines();
    while (peek()->kind != TK_RBRACE) {
        Token *name = expect(TK_IDENT, "field name");
        Field *field = find_field(type, name);
        if (!field) error_at(name->span, "unknown field");
        for (Node *item = node->lhs; item; item = item->next)
            if (item->member == field) error_at(name->span, "duplicate field");
        expect(TK_COLON, "':'");
        Node *item = new_node(ND_INITIALIZER, name->span);
        item->member = field;
        item->type = field->type;
        item->val = field->offset;
        item->lhs = parse_expected(field->type);
        if (item->lhs->type != field->type) error_at(name->span, "field type mismatch");
        *tail = item;
        tail = &item->next;
        count++;
        if (peek()->kind == TK_COMMA) advance();
        else if (peek()->kind != TK_NEWLINE && peek()->kind != TK_RBRACE)
            error_at(peek()->span, "expected ',' or end of line");
        skip_newlines();
    }
    advance();
    if (!count && !types[type].zeroable) error_at(span, "type requires an initializer");
    if (count) {
        for (Field *field = types[type].fields; field; field = field->next) count--;
        if (count) error_at(span, "missing fields in struct initializer");
    }
    return node;
}

static Node *parse_union_literal(Type type, Span span) {
    if (peek()->kind != TK_DOT) error_at(span, "union initializer requires a variant");
    advance();
    Token *name = expect(TK_IDENT, "variant name");
    Variant *variant = find_variant(type, name);
    if (!variant) error_at(name->span, "no such variant '%.*s'", name->span.len, name->text);
    Node *node = new_node(ND_LITERAL, span);
    node->type = type;
    node->slot = reserve_storage(type, span);
    Node *tag = new_node(ND_INITIALIZER, name->span);
    tag->type = types[type].tag_type;
    tag->lhs = new_node(ND_NUM, name->span);
    tag->lhs->type = tag->type;
    tag->lhs->number = (unsigned)variant->tag;
    node->lhs = tag;
    if (variant->type == TY_VOID) {
        expect(TK_LBRACE, "'{'");
        skip_newlines();
        expect(TK_RBRACE, "'}'");
    } else {
        if (peek()->kind != TK_LBRACE) error_at(peek()->span, "expected variant initializer");
        Node *payload = new_node(ND_INITIALIZER, name->span);
        payload->type = variant->type;
        payload->val = types[type].payload_offset;
        payload->lhs = parse_struct_literal(variant->type, span);
        tag->next = payload;
    }
    return node;
}

static Node *parse_array_literal(Span span) {
    // The array is live while its elements run, including any handler locals.
    // Track their peak separately from already-finished sibling scopes.
    int previous_peak = peak_bytes;
    peak_bytes = frame_used;
    Type context = expected_payload();
    Type expected = context >= 0 && types[context].kind == TYPE_ARRAY ? context : -1;
    Type element = expected < 0 ? -1 : types[expected].element;
    Node *node = new_node(ND_LITERAL, span);
    Node **tail = &node->lhs;
    int count = 0;
    skip_newlines();
    while (peek()->kind != TK_RBRACKET) {
        Node *value = parse_expected(element);
        if (value->type == TY_VOID) error_at(value->span, "array element cannot be void");
        if (element < 0) element = value->type;
        if (element != value->type) error_at(value->span, "array element type mismatch");
        Node *item = new_node(ND_INITIALIZER, value->span);
        item->type = element;
        item->lhs = value;
        *tail = item;
        tail = &item->next;
        count++;
        if (peek()->kind != TK_COMMA) break;
        advance();
        skip_newlines();
    }
    skip_newlines();
    expect(TK_RBRACKET, "']'");
    if (element < 0) error_at(span, "empty array requires a type");
    node->type = array_type(element, count, span);
    if (expected >= 0 && node->type != expected) error_at(span, "array length mismatch");
    frame_used = peak_bytes;
    node->slot = reserve_storage(node->type, span);
    if (previous_peak > peak_bytes) peak_bytes = previous_peak;
    int offset = 0;
    for (Node *item = node->lhs; item; item = item->next) {
        item->val = offset;
        offset += types[element].size;
    }
    return node;
}

static Node *string_node(Token *token) {
    Node *node = new_node(ND_STRING, token->span);
    node->type = slice_type(TY_U8, token->span);
    node->slot = reserve_storage(node->type, token->span);
    node->val = next_string++;
    node->literal = token;
    node->literal_next = string_literals;
    string_literals = node;
    return node;
}

static Node *parse_name(Token *name) {
    Type type = named_type(name);
    if (type >= 0 && types[type].kind == TYPE_UNION) return parse_union_literal(type, name->span);
    if (type >= 0 && peek()->kind == TK_LBRACE) return parse_struct_literal(type, name->span);
    if (peek()->kind == TK_LPAREN) return parse_call(name);
    int slot = sym_find(name);
    if (slot < 0) error_at(name->span, "undeclared variable '%.*s'", name->span.len, name->text);
    return variable_node(slot, name->span);
}

static Node *snapshot_node(Type type, int slot, Span span) {
    Node *node = new_node(ND_VAR, span);
    node->type = type;
    node->slot = slot;
    return node;
}

static Node *parse_try(Span span) {
    Node *source = parse_expr(31);
    if (!is_error_result(source->type)) error_at(span, "try requires an error result");
    if (!current_function || !is_error_result(current_function->result))
        error_at(span, "try requires a function returning T!E");
    if (types[current_function->result].error_type != types[source->type].error_type)
        error_at(span, "try error type does not match the function error type");
    Node *node = new_node(ND_TRY, span);
    node->type = types[source->type].element;
    node->lhs = source;
    node->slot = reserve_storage(source->type, span);
    node->rhs = new_node(ND_RETURN, span);
    node->rhs->function = current_function;
    Node *captured = snapshot_node(source->type, node->slot, span);
    node->rhs->lhs = error_conversion(current_function->result, captured, span);
    finish_return(node->rhs);
    return node;
}

static Node *parse_ok(Span span) {
    Type type = expected_literal;
    if (type < 0 || !is_error_result(type)) error_at(span, "ok requires an expected T!E type");
    expect(TK_LPAREN, "'('");
    Node *value;
    if (types[type].element == TY_VOID && peek()->kind == TK_RPAREN) {
        value = new_node(ND_NUM, span);
        value->type = TY_VOID;
    } else value = parse_expected(types[type].element);
    expect(TK_RPAREN, "')'");
    if (value->type != types[type].element) error_at(span, "ok payload type mismatch");
    return tagged_literal(type, 0, value, span);
}

static int scan_type(int cursor);
static int scan_atom_body(int cursor);

static int scan_type_atom(int cursor) {
    if (cursor >= ntokens) return -1;
    enter_nesting(tokens[cursor].span);
    int result = scan_atom_body(cursor);
    nesting--;
    return result;
}

static int scan_atom_body(int cursor) {
    Token *token = &tokens[cursor++];
    Import *import = find_import(token->module, token);
    if (import && cursor + 1 < ntokens && tokens[cursor].kind == TK_DOT) {
        Token member = tokens[cursor + 1];
        member.lookup_module = import->module;
        return member.kind == TK_IDENT && named_type(&member) >= 0 ? cursor + 2 : -1;
    }
    if (token->kind == TK_STAR || token->kind == TK_QUESTION) return scan_type_atom(cursor);
    if (token->kind == TK_LBRACKET) {
        if (cursor < ntokens && tokens[cursor].kind == TK_NUM) cursor++;
        if (cursor >= ntokens || tokens[cursor].kind != TK_RBRACKET) return -1;
        return scan_type_atom(cursor + 1);
    }
    if (token->kind == TK_LPAREN) {
        cursor = scan_type(cursor);
        return cursor >= 0 && cursor < ntokens && tokens[cursor].kind == TK_RPAREN ? cursor + 1 : -1;
    }
    return builtin_type(token) >= 0 || (token->kind == TK_IDENT && named_type(token) >= 0) ? cursor : -1;
}

static int scan_type(int cursor) {
    cursor = scan_type_atom(cursor);
    while (cursor >= 0 && cursor < ntokens && tokens[cursor].kind == TK_BANG)
        cursor = scan_type_atom(cursor + 1);
    return cursor;
}

static Node *platform_literal(Span span) {
    Token *name = expect(TK_IDENT, "platform literal");
    static const char *names[] = {"linux", "windows", "macos", "x86_64", "aarch64"};
    for (int i = 0; i < 5; i++) {
        if ((int)strlen(names[i]) != name->span.len || memcmp(names[i], name->text, (size_t)name->span.len) != 0) continue;
        Node *node = new_node(ND_NUM, span);
        node->type = i < 3 ? TY_OS : TY_ARCH;
        node->number = (unsigned)(i < 3 ? i + 1 : i - 2);
        return node;
    }
    error_at(name->span, "unknown platform literal");
    return NULL;
}

static Node *config_node(Token *token) {
    Node *node = new_node(ND_CONFIG, token->span);
    node->type = token->val == 0 ? TY_BOOL : token->val == 1 ? TY_OS : TY_ARCH;
    node->number = token->val == 0 ? (unsigned)!release_mode : 1;
    return node;
}

static Node *parse_module_expression(Token *member) {
    Type type = named_type(member);
    if (type >= 0 && peek()->kind == TK_BANG) {
        type = parse_type_suffix(type);
        if (peek()->kind != TK_LPAREN) error_at(peek()->span, "expected '(' after cast type");
        return parse_cast(type, member->span);
    }
    return parse_name(member);
}

// A leaf: number, variable, parenthesised expression, or a unary - / ~.
static Node *parse_primary(void) {
    Token *t = advance();
    if (t->kind == TK_STRING) return string_node(t);
    if (t->kind == TK_CONFIG) return config_node(t);
    if (t->kind == TK_DOT) return platform_literal(t->span);
    Token *member = qualified_member(t);
    if (member) return parse_module_expression(member);
    if (t->kind == TK_TRY) return parse_try(t->span);
    if (t->kind == TK_OK) return parse_ok(t->span);
    Type cast_type = builtin_type(t);
    int named = t->kind == TK_IDENT && named_type(t) >= 0;
    int array_cast = t->kind == TK_LBRACKET && scan_type(pos - 1) >= 0;
    if (t->kind == TK_STAR || t->kind == TK_QUESTION || array_cast || ((cast_type >= 0 || named) && peek()->kind == TK_BANG)) {
        pos--;
        Type type = parse_type();
        if (peek()->kind != TK_LPAREN) error_at(peek()->span, "expected '(' after cast type");
        return parse_cast(type, t->span);
    }
    if (t->kind == TK_NOTHING) {
        if (expected_literal < 0 || !is_optional(expected_literal))
            error_at(t->span, "nothing requires an optional pointer type");
        Node *node = new_node(ND_NOTHING, t->span);
        node->type = expected_literal;
        if (aggregate_type(node->type)) node->slot = reserve_storage(node->type, t->span);
        return node;
    }
    if (t->kind == TK_LBRACKET) return parse_array_literal(t->span);
    if (cast_type >= 0 && peek()->kind == TK_LPAREN) return parse_cast(cast_type, t->span);

    if (t->kind == TK_TRUE || t->kind == TK_FALSE) {
        Node *node = new_node(ND_NUM, t->span);
        node->number = t->kind == TK_TRUE;
        node->type = TY_BOOL;
        return node;
    }

    if (t->kind == TK_NUM || t->kind == TK_FLOAT || t->kind == TK_CHAR) return number_node(t);

    if (t->kind == TK_IDENT) return parse_name(t);

    if (t->kind == TK_LPAREN) {
        Node *inner = parse_expr(0);
        Token *close = advance();
        if (close->kind != TK_RPAREN) {
            error_at(close->span, "expected ')'");
        }
        return inner;
    }

    if (t->kind == TK_MINUS || t->kind == TK_TILDE || t->kind == TK_NOT || t->kind == TK_AMP)
        return parse_unary(t);

    error_at(t->span, "expected an expression");
    return NULL;   // unreachable
}

static Node *dereference_node(Node *node, Span span) {
    if (optional_pointer(node->type)) error_at(span, "optional pointer must be checked before dereference");
    if (types[node->type].kind != TYPE_POINTER)
        error_at(span, "dereference requires a pointer");
    if (types[node->type].element == TY_VOID) error_at(span, "cannot dereference void pointer");
    Node *dereference = new_node(ND_DEREF, span);
    dereference->type = types[node->type].element;
    dereference->lhs = node;
    return dereference;
}

static Node *parse_field(Node *base) {
    if (optional_pointer(base->type)) error_at(base->span, "optional pointer must be checked before field access");
    if (types[base->type].optional) error_at(base->span, "optional value must be checked before field access");
    if (types[base->type].kind == TYPE_POINTER) base = dereference_node(base, base->span);
    Token *name = expect(TK_IDENT, "field name");
    if (types[base->type].kind == TYPE_UNION) error_at(name->span, "union payload requires switch");
    if (sequence_type(base->type)) {
        int is_length = name->span.len == 3 && memcmp(name->text, "len", 3) == 0;
        int is_pointer = name->span.len == 3 && memcmp(name->text, "ptr", 3) == 0;
        if (!is_length && !is_pointer) error_at(name->span, "unknown array or slice property");
        Node *node = new_node(is_length ? ND_LENGTH : ND_ARRAY_PTR, name->span);
        node->lhs = base;
        node->type = is_length ? TY_I32 : pointer_type(types[base->type].element, name->span);
        if (is_length && types[base->type].kind == TYPE_SLICE) node->type = TY_U64;
        node->val = types[base->type].length;
        return node;
    }
    if (types[base->type].kind != TYPE_STRUCT) error_at(name->span, "field access requires a struct");
    Field *field = find_field(base->type, name);
    if (!field) error_at(name->span, "unknown field");
    Node *node = new_node(ND_FIELD, name->span);
    node->lhs = base;
    node->type = field->type;
    node->val = field->offset;
    return node;
}

static Node *parse_slice(Node *base, Node *start, Span span) {
    advance();
    Node *end = NULL;
    if (peek()->kind != TK_RBRACKET) {
        end = parse_expected(TY_I32);
        require_integer(end);
    }
    expect(TK_RBRACKET, "']'");
    Node *node = new_node(ND_SLICE, span);
    node->lhs = base;
    node->rhs = start;
    node->alternative = end;
    node->type = slice_type(types[base->type].element, span);
    node->slot = reserve_storage(node->type, span);
    return node;
}

static Node *parse_index(Node *base, Span span) {
    if (types[base->type].optional) error_at(span, "optional value must be checked before indexing");
    if (!sequence_type(base->type)) error_at(span, "indexing requires an array or slice");
    Node *index = NULL;
    if (peek()->kind != TK_RANGE) {
        index = parse_expected(TY_I32);
        require_integer(index);
    }
    if (peek()->kind == TK_RANGE) return parse_slice(base, index, span);
    expect(TK_RBRACKET, "']'");
    Node *node = new_node(ND_INDEX, span);
    node->lhs = base;
    node->rhs = index;
    node->type = types[base->type].element;
    node->val = types[base->type].length;
    return node;
}

static Node *parse_leaf(void) {
    Node *node = parse_primary();
    while (peek()->kind == TK_DEREF || peek()->kind == TK_DOT || peek()->kind == TK_LBRACKET) {
        Token *token = advance();
        if (token->kind == TK_DOT && peek()->kind == TK_BANG) {
            advance();
            if (!is_optional(node->type)) error_at(token->span, "unwrap requires an optional pointer or value");
            Node *unwrapped = new_node(ND_UNWRAP, token->span);
            unwrapped->type = types[node->type].element;
            unwrapped->lhs = node;
            node = unwrapped;
            continue;
        }
        node = token->kind == TK_DEREF ? dereference_node(node, token->span) :
               token->kind == TK_DOT ? parse_field(node) : parse_index(node, token->span);
    }
    return node;
}

static Node *binary_node(NodeKind kind, Node *lhs, Node *rhs) {
    if (lhs->type == TY_VOID || rhs->type == TY_VOID)
        error_at(lhs->span, "void value cannot be used in an expression");
    Type result = TY_I32;
    if (kind == ND_EQ || kind == ND_NE) {
        if (types[lhs->type].optional && lhs->type == rhs->type &&
            (lhs->kind == ND_NOTHING || rhs->kind == ND_NOTHING)) {
            Node *node = new_node(ND_OPTIONAL_TEST, lhs->span);
            node->lhs = lhs->kind == ND_NOTHING ? rhs : lhs;
            node->type = TY_BOOL;
            node->val = kind;
            return node;
        }
        if (aggregate_type(lhs->type)) error_at(lhs->span, "equality requires scalar operands");
        if (lhs->type != rhs->type)
            error_at(rhs->span, "equality operands must have the same type");
        result = TY_BOOL;
    } else if (kind == ND_LOGAND || kind == ND_LOGOR) {
        require_type(lhs, TY_BOOL);
        require_type(rhs, TY_BOOL);
        result = TY_BOOL;
    } else if (float_type(lhs->type)) {
        if (lhs->type != rhs->type) error_at(rhs->span, "float operands must have the same type");
        if (kind != ND_ADD && kind != ND_SUB && kind != ND_MUL && kind != ND_DIV &&
            !(kind >= ND_LT && kind <= ND_GE)) error_at(lhs->span, "operator requires integer operands");
        result = kind >= ND_LT && kind <= ND_GE ? TY_BOOL : lhs->type;
    } else {
        require_integer(lhs);
        require_integer(rhs);
        if (kind == ND_SHL || kind == ND_SHR) require_type(rhs, TY_I32);
        else if (lhs->type != rhs->type) error_at(rhs->span, "integer operands must have the same type");
        result = kind >= ND_LT && kind <= ND_GE ? TY_BOOL : lhs->type;
    }
    Node *node = new_node(kind, span_join(lhs->span, rhs->span));
    node->lhs = lhs;
    node->rhs = rhs;
    node->type = result;
    return node;
}

static Node *parse_expr(int min_bp) {
    enter_nesting(peek()->span);
    Node *lhs = parse_leaf();

    for (;;) {
        Token *t = peek();
        int bp = infix_bp(t->kind);
        if (bp == 0 || bp < min_bp) break;

        NodeKind kind = infix_node_kind(t->kind);
        advance();
        Type saved = expected_literal;
        if ((integer_type(lhs->type) || float_type(lhs->type)) &&
            t->kind != TK_AND && t->kind != TK_OR && t->kind != TK_ORELSE)
            expected_literal = t->kind == TK_SHL || t->kind == TK_SHR ? TY_I32 : lhs->type;
        if ((t->kind == TK_EQ || t->kind == TK_NE) && is_optional(lhs->type)) expected_literal = lhs->type;
        if (t->kind == TK_ORELSE) {
            if (!is_optional(lhs->type)) error_at(t->span, "orelse requires an optional pointer or value");
            expected_literal = types[lhs->type].element;
        }
        Node *rhs = parse_expr(bp + 1);
        expected_literal = saved;
        if (t->kind == TK_ORELSE) {
            if (rhs->type != types[lhs->type].element) error_at(rhs->span, "orelse fallback type mismatch");
            Node *node = new_node(ND_ORELSE, t->span);
            node->type = rhs->type;
            node->lhs = lhs;
            node->rhs = rhs;
            lhs = node;
        } else lhs = binary_node(kind, lhs, rhs);
    }
    if (min_bp == 0 && peek()->kind == TK_ELSE && is_error_result(lhs->type)) {
        Token *token = advance();
        lhs = parse_error_handler(lhs, token->span);
    }
    nesting--;
    return lhs;
}

static int evaluate_config_node(Node *node, uint64_t *value, int *uses_config);

static int evaluate_config(Node *node, uint64_t *value, int *uses_config) {
    enter_nesting(node->span);
    int known = evaluate_config_node(node, value, uses_config);
    nesting--;
    return known;
}

static int evaluate_config_node(Node *node, uint64_t *value, int *uses_config) {
    if (float_type(node->type)) return 0;
    if (node->kind == ND_CONFIG || node->kind == ND_NUM) {
        if (node->kind == ND_CONFIG) *uses_config = 1;
        *value = node->number;
        return 1;
    }
    uint64_t left, right;
    if (node->kind == ND_LOGNOT) {
        if (!evaluate_config(node->lhs, &left, uses_config)) return 0;
        *value = !left;
        return 1;
    }
    if (node->kind != ND_EQ && node->kind != ND_NE && node->kind != ND_LOGAND && node->kind != ND_LOGOR) return 0;
    if (!evaluate_config(node->lhs, &left, uses_config) || !evaluate_config(node->rhs, &right, uses_config)) return 0;
    *value = node->kind == ND_EQ ? left == right : node->kind == ND_NE ? left != right :
             node->kind == ND_LOGAND ? left && right : left || right;
    return 1;
}

static int config_condition(Node *node, int *truth) {
    uint64_t value;
    int uses_config = 0;
    if (node->type != TY_BOOL || !evaluate_config(node, &value, &uses_config) || !uses_config) return 0;
    *truth = value != 0;
    return 1;
}

static void skip_raw_block(void) {
    expect(TK_LBRACE, "'{'");
    int depth = 1;
    while (depth) {
        if (pos >= ntokens || peek()->kind == TK_EOF)
            error_at(tokens[pos < ntokens ? pos : ntokens - 1].span, "expected '}'");
        Token *token = advance();
        if (token->kind == TK_LBRACE) depth++;
        else if (token->kind == TK_RBRACE) depth--;
    }
}

static void skip_raw_if(void) {
    expect(TK_IF, "'if'");
    while (pos < ntokens && peek()->kind != TK_LBRACE) advance();
    if (pos >= ntokens) error_at(tokens[ntokens - 1].span, "expected '{'");
    skip_raw_block();
    int end = pos;
    skip_newlines();
    if (peek()->kind != TK_ELSE) { pos = end; return; }
    advance();
    if (peek()->kind == TK_IF) {
        enter_nesting(peek()->span);
        skip_raw_if();
        nesting--;
    } else skip_raw_block();
}

// Every statement must end at a newline or EOF. Consume the newline if present.
static void end_statement(void) {
    Token *t = peek();
    if (t->kind == TK_NEWLINE) { advance(); return; }
    if (t->kind == TK_EOF || t->kind == TK_RBRACE) return;
    error_at(t->span, "expected end of line after statement");
}

// One statement:
//   IDENT ":=" expr    declaration  (RHS parsed BEFORE the name is declared,
//                                    so `x := x` correctly errors)
//   IDENT "=" expr     assignment   (name must already exist)
//   expr               expression, its value flows to the exit code
// Returns NULL at end of input.
static Type parse_type(void);

static int is_assignment(TokenKind kind) {
    return kind == TK_COLONEQ || kind == TK_ASSIGN ||
           (kind >= TK_ADD_ASSIGN && kind <= TK_MOD_ASSIGN);
}

static Node *parse_typed_declaration(void) {
    Token *name = advance();
    advance();
    Type type = parse_type();
    if (type == TY_VOID) error_at(name->span, "cannot declare void variable");
    Node *value;
    if (peek()->kind == TK_ASSIGN) {
        advance();
        value = parse_expected(type);
    } else {
        if (!types[type].zeroable) error_at(name->span, "type requires an initializer");
        value = new_node(ND_NUM, name->span);
        value->type = type;
        if (aggregate_type(type)) {
            value->kind = ND_LITERAL;
            value->slot = reserve_storage(type, name->span);
        }
    }
    end_statement();
    int slot = sym_declare(name, type);
    return assignment_node(slot, value, name->span);
}

static Node *parse_assignment(void) {
    Token *name = advance();
    Token *op = advance();
    int target = op->kind == TK_COLONEQ ? -1 : sym_find(name);
    Node *rhs = parse_expected(target < 0 ? -1 : syms[target].type);
    end_statement();
    int slot;
    if (op->kind == TK_COLONEQ) {
        slot = sym_declare(name, rhs->type);
    } else {
        slot = sym_find(name);
        if (slot < 0)
            error_at(name->span, "assignment to undeclared variable '%.*s'",
                     name->span.len, name->text);
        if (op->kind >= TK_ADD_ASSIGN && op->kind <= TK_MOD_ASSIGN) {
            static const NodeKind kinds[] = {ND_ADD, ND_SUB, ND_MUL, ND_DIV, ND_MOD};
            rhs = binary_node(kinds[op->kind - TK_ADD_ASSIGN], variable_node(slot, name->span), rhs);
        }
    }
    return assignment_node(slot, rhs, name->span);
}

static Node *parse_statement(void);
static Node *parse_if(void);
static Node *parse_if_mode(int configuration_chain);
static int active_loop = -1;
static int next_loop;

static Node *parse_block(void) {
    Token *open = expect(TK_LBRACE, "'{'");
    int saved_symbols = nsyms;
    int saved_frame = frame_used;
    CleanupScope scope = {.parent = current_scope};
    current_scope = &scope;
    Node *block = new_node(ND_BLOCK, open->span);
    Node **tail = &block->lhs;
    for (;;) {
        skip_newlines();
        if (peek()->kind == TK_RBRACE) break;
        if (peek()->kind == TK_EOF) error_at(peek()->span, "expected '}'");
        Node *statement = parse_statement();
        *tail = statement;
        tail = &statement->next;
    }
    advance();
    block->cleanup = scope.defers;
    current_scope = scope.parent;
    nsyms = saved_symbols;
    frame_used = saved_frame;
    return block;
}

static Node *parse_config_if(Node *condition, int truth) {
    Node *selected = new_node(ND_BLOCK, condition->span);
    if (truth) selected = parse_block();
    else skip_raw_block();
    int end = pos;
    skip_newlines();
    if (peek()->kind != TK_ELSE) { pos = end; return selected; }
    advance();
    if (truth) {
        if (peek()->kind == TK_IF) skip_raw_if();
        else skip_raw_block();
    } else selected = peek()->kind == TK_IF ? parse_if_mode(1) : parse_block();
    return selected;
}

static Node *parse_if_body(int configuration_chain);

static Node *parse_if_mode(int configuration_chain) {
    enter_nesting(peek()->span);
    Node *node = parse_if_body(configuration_chain);
    nesting--;
    return node;
}

static Node *parse_if_body(int configuration_chain) {
    Token *token = advance();
    Node *node = new_node(ND_IF, token->span);
    int saved_symbols = nsyms;
    int saved_frame = frame_used;
    Token *binding = NULL;
    if (peek()->kind == TK_IDENT && peek2()->kind == TK_COLONEQ) {
        binding = advance();
        advance();
    }
    node->lhs = parse_expr(0);
    int truth;
    if (!binding && config_condition(node->lhs, &truth)) return parse_config_if(node->lhs, truth);
    uint64_t constant;
    int uses_config = 0;
    if (!binding && configuration_chain && node->lhs->type == TY_BOOL &&
        evaluate_config(node->lhs, &constant, &uses_config)) return parse_config_if(node->lhs, constant != 0);
    if (binding) {
        if (!is_optional(node->lhs->type)) error_at(node->lhs->span, "binding requires an optional pointer or value");
        if (types[node->lhs->type].element == TY_VOID) error_at(binding->span, "void optional cannot bind a value; use switch");
        int slot = sym_declare(binding, types[node->lhs->type].element);
        node->slot = syms[slot].offset;
    } else if (node->lhs->type != TY_BOOL)
        error_at(node->lhs->span, "condition requires bool");
    node->rhs = parse_block();
    nsyms = saved_symbols;
    frame_used = saved_frame;
    int end = pos;
    skip_newlines();
    if (peek()->kind == TK_ELSE) {
        advance();
        node->alternative = peek()->kind == TK_IF ? parse_if_mode(configuration_chain) : parse_block();
    } else {
        pos = end;
    }
    return node;
}

static Node *parse_if(void) {
    return parse_if_mode(0);
}

static Node *find_switch_case(Node *node, Variant *variant) {
    for (Node *arm = node->rhs; arm; arm = arm->next)
        if (arm->variant == variant) return arm;
    return NULL;
}

static void check_switch(Node *node) {
    size_t bytes = 1;
    for (Variant *variant = types[node->lhs->type].variants; variant; variant = variant->next)
        if (!find_switch_case(node, variant)) bytes += (size_t)variant->name->span.len + 2;
    Node *otherwise = find_switch_case(node, NULL);
    if (otherwise && bytes == 1) error_at(otherwise->span, "unreachable else");
    if (otherwise || bytes == 1) return;
    char *missing = arena_alloc(ast_arena, bytes);
    size_t length = 0;
    for (Variant *variant = types[node->lhs->type].variants; variant; variant = variant->next) {
        if (find_switch_case(node, variant)) continue;
        if (length) { missing[length++] = ','; missing[length++] = ' '; }
        memcpy(missing + length, variant->name->text, (size_t)variant->name->span.len);
        length += (size_t)variant->name->span.len;
    }
    missing[length] = '\0';
    error_at(node->span, "unhandled cases: %s", missing);
}

static Node *parse_switch_arm(Node *node) {
    Token *name = advance();
    Node *arm = new_node(ND_CASE, name->span);
    if (name->kind != TK_ELSE) {
        if (name->kind != TK_IDENT && name->kind != TK_NOTHING && name->kind != TK_OK)
            error_at(name->span, "expected variant name or else");
        arm->variant = find_variant(node->lhs->type, name);
        if (!arm->variant) error_at(name->span, "no such variant '%.*s'", name->span.len, name->text);
    }
    if (find_switch_case(node, arm->variant))
        error_at(name->span, arm->variant ? "duplicate case" : "duplicate else");
    int saved_symbols = nsyms;
    int saved_frame = frame_used;
    if (arm->variant && peek()->kind == TK_IDENT) {
        Token *binding = advance();
        if (arm->variant->type == TY_VOID) error_at(binding->span, "void variant cannot bind a value");
        int slot = sym_declare(binding, arm->variant->type);
        arm->slot = syms[slot].offset;
    }
    expect(TK_FAT_ARROW, "'=>'");
    skip_newlines();
    CleanupScope scope = {.parent = current_scope};
    current_scope = &scope;
    if (peek()->kind == TK_LBRACE) {
        arm->lhs = parse_block();
        end_statement();
    } else arm->lhs = parse_statement();
    if (!arm->lhs) error_at(peek()->span, "expected switch arm body");
    if (scope.defers) {
        Node *block = new_node(ND_BLOCK, name->span);
        block->lhs = arm->lhs;
        block->cleanup = scope.defers;
        arm->lhs = block;
    }
    current_scope = scope.parent;
    nsyms = saved_symbols;
    frame_used = saved_frame;
    return arm;
}

static Node *parse_switch(void) {
    Token *token = advance();
    Node *node = new_node(ND_SWITCH, token->span);
    node->type = TY_VOID;
    node->lhs = parse_expr(0);
    if (types[node->lhs->type].kind != TYPE_UNION && !optional_pointer(node->lhs->type))
        error_at(node->lhs->span, "switch requires a union");
    node->slot = reserve_storage(node->lhs->type, token->span);
    expect(TK_LBRACE, "'{'");
    Node **tail = &node->rhs;
    skip_newlines();
    while (peek()->kind != TK_RBRACE) {
        Node *arm = parse_switch_arm(node);
        *tail = arm;
        tail = &arm->next;
        skip_newlines();
    }
    advance();
    check_switch(node);
    return node;
}

static void parse_loop_body(Node *node) {
    int previous = active_loop;
    CleanupScope *previous_boundary = loop_boundary;
    loop_boundary = current_scope;
    node->slot = next_loop++;
    active_loop = node->slot;
    node->rhs = parse_block();
    active_loop = previous;
    loop_boundary = previous_boundary;
}

static Node *parse_while(void) {
    Token *token = advance();
    Node *node = new_node(ND_WHILE, token->span);
    node->lhs = parse_expr(0);
    if (node->lhs->type != TY_BOOL)
        error_at(node->lhs->span, "condition requires bool");
    parse_loop_body(node);
    return node;
}

static Node *range_loop(int slot, int bound, Span span) {
    Node *loop = new_node(ND_WHILE, span);
    loop->lhs = binary_node(ND_LT, variable_node(slot, span), variable_node(bound, span));
    Node *one = new_node(ND_NUM, span);
    one->type = syms[slot].type;
    one->number = 1;
    Node *step = binary_node(ND_ADD, variable_node(slot, span), one);
    loop->alternative = assignment_node(slot, step, span);
    parse_loop_body(loop);
    return loop;
}

static Node *parse_range_for(Token *name, Token *first, Node *start, Span span) {
    advance();
    require_integer(start);
    Node *end = parse_expected(start->type);
    require_integer(end);
    if (start->type != end->type && start->kind == ND_NUM &&
        first->kind == TK_NUM && !first->suffixed && start->number <= integer_limit(end->type, 0))
        start->type = end->type;
    if (start->type != end->type) error_at(end->span, "range endpoints must have the same integer type");
    int slot = sym_declare(name, start->type);
    int bound = anonymous_slot(end->type, span);
    Node *block = new_node(ND_BLOCK, span);
    block->lhs = assignment_node(slot, start, name->span);
    block->lhs->next = assignment_node(bound, end, end->span);
    block->lhs->next->next = range_loop(slot, bound, span);
    return block;
}

static Node *parse_collection_for(Token *name, Node *source, Span span) {
    if (types[source->type].kind != TYPE_SLICE) error_at(source->span, "iteration requires a slice or integer range");
    int sequence = anonymous_slot(source->type, span);
    int index = anonymous_slot(TY_U64, span);
    int bound = anonymous_slot(TY_U64, span);
    Type element = types[source->type].element;
    int value = sym_declare(name, element);
    Node *zero = new_node(ND_NUM, span);
    zero->type = TY_U64;
    Node *length = new_node(ND_LENGTH, span);
    length->type = TY_U64;
    length->lhs = variable_node(sequence, span);
    Node *block = new_node(ND_BLOCK, span);
    block->lhs = assignment_node(sequence, source, source->span);
    block->lhs->next = assignment_node(index, zero, span);
    block->lhs->next->next = assignment_node(bound, length, span);
    Node *loop = range_loop(index, bound, span);
    block->lhs->next->next->next = loop;
    Node *item = new_node(ND_INDEX, span);
    item->type = element;
    item->lhs = variable_node(sequence, span);
    item->rhs = variable_node(index, span);
    Node *binding = assignment_node(value, item, name->span);
    binding->next = loop->rhs->lhs;
    loop->rhs->lhs = binding;
    return block;
}

static Node *parse_for(void) {
    Token *token = advance();
    Token *name = expect(TK_IDENT, "loop variable");
    expect(TK_IN, "'in'");
    Token *first = peek();
    Node *source = parse_expr(0);
    int saved_symbols = nsyms;
    int saved_frame = frame_used;
    Node *block = peek()->kind == TK_RANGE ? parse_range_for(name, first, source, token->span) :
                  parse_collection_for(name, source, token->span);
    nsyms = saved_symbols;
    frame_used = saved_frame;
    return block;
}

static Node *parse_loop_jump(void) {
    Token *token = advance();
    if (active_loop < 0) {
        error_at(token->span, "%s outside a loop",
                 token->kind == TK_BREAK ? "break" : "continue");
    }
    Node *node = new_node(token->kind == TK_BREAK ? ND_BREAK : ND_CONTINUE, token->span);
    node->slot = active_loop;
    node->cleanup = capture_cleanup(loop_boundary);
    return node;
}

static Node *parse_return(void) {
    Token *token = advance();
    if (!current_function) error_at(token->span, "return outside a function");
    Node *node = new_node(ND_RETURN, token->span);
    node->function = current_function;
    Type type = TY_VOID;
    if (peek()->kind != TK_NEWLINE && peek()->kind != TK_RBRACE && peek()->kind != TK_EOF) {
        node->lhs = parse_expected(current_function->result);
        type = node->lhs->type;
    }
    if (type != current_function->result) error_at(token->span, "return type mismatch");
    finish_return(node);
    return node;
}

static Node *parse_error_handler(Node *source, Span span) {
    Node *node = new_node(ND_HANDLE, span);
    node->type = types[source->type].element;
    node->lhs = source;
    node->slot = reserve_storage(source->type, span);
    int saved_symbols = nsyms;
    int saved_frame = frame_used;
    int binding = -1;
    if (peek()->kind == TK_PIPE) {
        advance();
        Token *name = expect(TK_IDENT, "error binding name");
        expect(TK_PIPE, "'|'");
        binding = sym_declare(name, types[source->type].error_type);
    }
    if (peek()->kind == TK_LBRACE) node->rhs = parse_block();
    else if (peek()->kind == TK_RETURN) node->rhs = parse_return();
    else if (peek()->kind == TK_BREAK || peek()->kind == TK_CONTINUE) node->rhs = parse_loop_jump();
    else error_at(peek()->span, "error handler must exit with return, break, or continue");
    if (node->type != TY_VOID && !always_exits(node->rhs)) error_at(span, "error handler must exit on every path");
    if (binding >= 0) {
        Node *block = new_node(ND_BLOCK, span);
        Node *captured = snapshot_node(source->type, node->slot, span);
        block->lhs = assignment_node(binding, error_conversion(types[source->type].error_type, captured, span), span);
        block->lhs->next = node->rhs;
        node->rhs = block;
    }
    nsyms = saved_symbols;
    frame_used = saved_frame;
    return node;
}

static Node *parse_defer(void) {
    Token *token = advance();
    if (!current_scope) error_at(token->span, "defer requires a block scope");
    Node *call = parse_expr(0);
    if (call->kind != ND_CALL) error_at(token->span, "defer requires a function call");
    if (must_use(call->type)) error_at(token->span, "deferred result must be handled; use a wrapper function");
    // Deferred argument scopes execute later, alongside still-live locals.
    frame_used = peak_bytes;
    end_statement();
    Cleanup *cleanup = arena_alloc(ast_arena, sizeof(Cleanup));
    *cleanup = (Cleanup){.call = call, .next = current_scope->defers};
    current_scope->defers = cleanup;
    return new_node(ND_DEFER, token->span);
}

static Node *parse_discard(void) {
    Token *token = advance();
    advance();
    Node *node = new_node(ND_DISCARD, token->span);
    node->type = TY_VOID;
    node->lhs = parse_expected(-1);
    end_statement();
    return node;
}

static Node *parse_statement_body(void);

static Node *parse_statement(void) {
    enter_nesting(peek()->span);
    Node *node = parse_statement_body();
    nesting--;
    return node;
}

static Node *parse_statement_body(void) {
    skip_newlines();
    if (peek()->kind == TK_EOF || peek()->kind == TK_RBRACE) return NULL;
    if (peek()->kind == TK_IDENT && peek()->span.len == 1 && peek()->text[0] == '_' && peek2()->kind == TK_ASSIGN)
        return parse_discard();
    if (peek()->kind != TK_IDENT && peek()->kind != TK_STRING && peek()->text != NULL &&
        (is_assignment(peek2()->kind) || peek2()->kind == TK_COLON)) {
        error_at(peek()->span, "reserved name '%.*s'",
                 peek()->span.len, peek()->text);
    }
    if (peek()->kind == TK_IDENT && is_assignment(peek2()->kind))
        return parse_assignment();
    if (peek()->kind == TK_IDENT && peek2()->kind == TK_COLON)
        return parse_typed_declaration();
    if (peek()->kind == TK_DEFER) return parse_defer();
    if (peek()->kind == TK_IF || peek()->kind == TK_WHILE || peek()->kind == TK_FOR || peek()->kind == TK_SWITCH ||
        peek()->kind == TK_BREAK || peek()->kind == TK_CONTINUE || peek()->kind == TK_RETURN) {
        Node *node = peek()->kind == TK_IF ? parse_if() :
                     peek()->kind == TK_SWITCH ? parse_switch() :
                     peek()->kind == TK_WHILE ? parse_while() :
                     peek()->kind == TK_FOR ? parse_for() :
                     peek()->kind == TK_RETURN ? parse_return() : parse_loop_jump();
        end_statement();
        return node;
    }

    Node *e = parse_expr(0);
    if (is_assignment(peek()->kind)) {
        Token *op = advance();
        if (op->kind == TK_COLONEQ) error_at(op->span, "declaration requires a name");
        Node *rhs = parse_expected(e->type);
        Node *assignment = store_node(e, rhs, op->span);
        if (op->kind != TK_ASSIGN) {
            static const NodeKind kinds[] = {ND_ADD, ND_SUB, ND_MUL, ND_DIV, ND_MOD};
            (void)binary_node(kinds[op->kind - TK_ADD_ASSIGN], e, rhs);
            assignment->kind = ND_COMPOUND;
            assignment->val = kinds[op->kind - TK_ADD_ASSIGN];
        }
        e = assignment;
    }
    end_statement();
    if (must_use(e->type) && e->kind != ND_ASSIGN)
        error_at(e->span, "%s result must be used; write _ = ... to discard",
                 is_optional(e->type) ? "optional" : "error");
    return e;
}

static Type parse_type_atom_body(void);

static Type parse_type_atom(void) {
    enter_nesting(peek()->span);
    Type type = parse_type_atom_body();
    nesting--;
    return type;
}

static Type parse_type_atom_body(void) {
    Token *token = peek();
    if (find_import(token->module, token) && peek2()->kind == TK_DOT) {
        advance();
        Token *member = qualified_member(token);
        Type type = named_type(member);
        if (type < 0) error_at(member->span, "unknown module type");
        return type;
    }
    if (token->kind == TK_LPAREN) {
        advance();
        Type type = parse_type();
        expect(TK_RPAREN, "')'");
        return type;
    }
    if (token->kind == TK_QUESTION) {
        advance();
        return optional_type(parse_type_atom(), token->span);
    }
    if (token->kind == TK_STAR) {
        advance();
        return pointer_type(parse_type_atom(), token->span);
    }
    if (token->kind == TK_LBRACKET) {
        advance();
        if (peek()->kind == TK_RBRACKET) {
            advance();
            return slice_type(parse_type_atom(), token->span);
        }
        Token *length = expect(TK_NUM, "array length");
        if (length->number > INT_MAX - 32) error_at(length->span, "array length too large");
        if (length->number > integer_limit(length->literal_type, 0))
            error_at(length->span, "integer literal too large");
        expect(TK_RBRACKET, "']'");
        return array_type(parse_type_atom(), (int)length->number, token->span);
    }
    Type named = token->kind == TK_IDENT ? named_type(token) : -1;
    if (named >= 0) { advance(); return named; }
    Type builtin = builtin_type(token);
    if (builtin >= 0) { advance(); return builtin; }
    error_at(token->span, "expected a supported type");
    return TY_VOID;
}

static Type parse_type_suffix(Type type) {
    while (peek()->kind == TK_BANG) {
        Token *token = advance();
        type = result_type(type, parse_type_atom(), token->span);
    }
    return type;
}

static Type parse_type(void) {
    return parse_type_suffix(parse_type_atom());
}

static void parse_parameters(Function *function) {
    expect(TK_LPAREN, "'('");
    Parameter **tail = &function->parameters;
    while (peek()->kind != TK_RPAREN) {
        Parameter *parameter = arena_alloc(ast_arena, sizeof(Parameter));
        parameter->name = expect(TK_IDENT, "parameter name");
        expect(TK_COLON, "':'");
        parameter->type = parse_type();
        if (parameter->type == TY_VOID) error_at(parameter->name->span, "void parameter");
        parameter->slot = 0;
        parameter->register_index = -1;
        parameter->registers[0] = 0;
        parameter->registers[1] = 0;
        parameter->stack_offset = 0;
        parameter->next = NULL;
        *tail = parameter;
        tail = &parameter->next;
        function->parameter_count++;
        if (peek()->kind != TK_COMMA) break;
        advance();
    }
    expect(TK_RPAREN, "')'");
}

static void skip_function_body(void) {
    expect(TK_LBRACE, "'{'");
    int depth = 1;
    while (depth) {
        Token *token = peek();
        if (token->kind == TK_EOF) error_at(token->span, "expected '}'");
        if (token->kind == TK_LBRACE) depth++;
        if (token->kind == TK_RBRACE) depth--;
        advance();
    }
    end_statement();
}

static int declaration_prefix(int *exported, int *public) {
    int external = 0;
    *exported = 0;
    *public = 0;
    if (peek()->kind == TK_PUB) { advance(); *public = 1; }
    if (peek()->kind == TK_EXTERN) {
        advance();
        external = 1;
        if (peek()->kind != TK_STRUCT) {
            Token *linkage = expect(TK_STRING, "\"c\" linkage");
            if (linkage->val != 1 || linkage->text[0] != 'c')
                error_at(linkage->span, "only \"c\" linkage is supported");
        }
    } else if (peek()->kind == TK_EXPORT) {
        advance();
        *exported = 1;
    }
    return external;
}

static void collect_functions(void) {
    Function **tail = &functions;
    int identifier = 0;
    skip_newlines();
    while (peek()->kind != TK_EOF) {
        int exported, public;
        int external = declaration_prefix(&exported, &public);
        if (peek()->kind == TK_STRUCT || peek()->kind == TK_UNION) {
            if (exported) error_at(peek()->span, "export requires a function");
            advance();
            advance();
            skip_function_body();
            skip_newlines();
            continue;
        }
        expect(TK_FN, "function declaration");
        Token *name = expect(TK_IDENT, "function name");
        if (find_function(name)) error_at(name->span, "duplicate function");
        Function *function = arena_alloc(ast_arena, sizeof(Function));
        *function = (Function){0};
        function->name = name;
        function->result = TY_VOID;
        function->identifier = identifier++;
        function->external = external;
        function->exported = exported;
        function->public = public;
        if (exported) {
            for (Function *previous = functions; previous; previous = previous->next)
                if (previous->exported && same_name(previous->name, name))
                    error_at(name->span, "duplicate exported symbol");
        }
        if (external) c_runtime = 1;
        if (exported && name->span.len == 6 && memcmp(name->text, "_start", 6) == 0)
            error_at(name->span, "reserved linker symbol _start");
        parse_parameters(function);
        if (peek()->kind == TK_ARROW) { advance(); function->result = parse_type(); }
        if (external && types[function->result].kind == TYPE_POINTER)
            error_at(name->span, "C pointer return must use ?*T");
        function->body_start = pos;
        if (external) end_statement();
        else skip_function_body();
        *tail = function;
        tail = &function->next;
        skip_newlines();
    }
}

static void collect_type_names(void) {
    int start = pos;
    skip_newlines();
    while (peek()->kind != TK_EOF) {
        int exported, public;
        int external = declaration_prefix(&exported, &public);
        Token *token = advance();
        if (token->kind == TK_STRUCT || token->kind == TK_UNION) {
            if (external && token->kind == TK_UNION) error_at(token->span, "extern requires a struct or function");
            Token *name = expect(TK_IDENT, "type name");
            if (named_type(name) >= 0) error_at(name->span, "duplicate type");
            if (ntypes == MAX_TYPES) error_at(name->span, "too many types");
            types[ntypes++] = (TypeInfo){.kind = token->kind == TK_UNION ? TYPE_UNION : TYPE_STRUCT,
                                        .name = name, .body_start = pos, .public = public};
        } else if (token->kind == TK_FN) {
            while (peek()->kind != TK_LBRACE && peek()->kind != TK_EOF &&
                   !(external && peek()->kind == TK_NEWLINE)) advance();
            if (external && peek()->kind == TK_LBRACE)
                error_at(peek()->span, "extern function cannot have a body");
            if (external) { skip_newlines(); continue; }
        } else {
            error_at(token->span, "expected function, struct, or union declaration");
        }
        skip_function_body();
        skip_newlines();
    }
    pos = start;
}

static void parse_record_fields(Type type) {
    expect(TK_LBRACE, "'{'");
    Field **tail = &types[type].fields;
    skip_newlines();
    while (peek()->kind != TK_RBRACE) {
        Token *name = expect(TK_IDENT, "field name");
        if (find_field(type, name)) error_at(name->span, "duplicate field");
        expect(TK_COLON, "':'");
        Field *field = arena_alloc(ast_arena, sizeof(Field));
        field->name = name;
        field->type = parse_type();
        if (field->type == TY_VOID) error_at(name->span, "void field");
        field->offset = 0;
        field->next = NULL;
        *tail = field;
        tail = &field->next;
        if (peek()->kind == TK_COMMA) advance();
        else end_statement();
        skip_newlines();
    }
    advance();
}

static Type parse_variant_type(void) {
    if (peek()->kind != TK_LBRACE) {
        if (builtin_type(peek()) != TY_VOID) error_at(peek()->span, "expected payload fields or void");
        advance();
        if (peek()->kind == TK_BANG) error_at(peek()->span, "expected payload fields or void");
        return TY_VOID;
    }
    if (ntypes == MAX_TYPES) error_at(peek()->span, "too many types");
    Type type = ntypes++;
    types[type] = (TypeInfo){.kind = TYPE_STRUCT};
    parse_record_fields(type);
    return type;
}

static void parse_union_variants(Type type) {
    expect(TK_LBRACE, "'{'");
    Variant **tail = &types[type].variants;
    skip_newlines();
    while (peek()->kind != TK_RBRACE) {
        Token *name = expect(TK_IDENT, "variant name");
        if (find_variant(type, name)) error_at(name->span, "duplicate variant");
        expect(TK_COLON, "':'");
        Variant *variant = arena_alloc(ast_arena, sizeof(Variant));
        *variant = (Variant){.name = name, .type = parse_variant_type(),
                             .tag = types[type].variant_count++};
        *tail = variant;
        tail = &variant->next;
        if (peek()->kind == TK_COMMA) advance();
        else end_statement();
        skip_newlines();
    }
    advance();
}

static void collect_types(void) {
    int start = pos;
    collect_type_names();
    for (int i = PRIMITIVE_TYPES; i < ntypes; i++) {
        if (!types[i].name) continue;
        pos = types[i].body_start;
        if (types[i].kind == TYPE_STRUCT) parse_record_fields(i);
        else if (types[i].kind == TYPE_UNION) parse_union_variants(i);
    }
    for (int i = 3; i < ntypes; i++)
        finish_type(i, types[i].name ? types[i].name->span : tokens[start].span);
    pos = start;
}

static int always_transfers(Node *node, int loop_jumps) {
    if (node->kind == ND_RETURN || (loop_jumps && (node->kind == ND_BREAK || node->kind == ND_CONTINUE))) return 1;
    if (node->kind == ND_IF)
        return node->alternative && always_transfers(node->rhs, loop_jumps) && always_transfers(node->alternative, loop_jumps);
    if (node->kind == ND_SWITCH) {
        for (Node *arm = node->rhs; arm; arm = arm->next)
            if (!always_transfers(arm->lhs, loop_jumps)) return 0;
        return 1;
    }
    if (node->kind == ND_BLOCK) {
        for (Node *statement = node->lhs; statement; statement = statement->next)
            if (always_transfers(statement, loop_jumps)) return 1;
    }
    return 0;
}

static int always_returns(Node *node) {
    return always_transfers(node, 0);
}

static int always_exits(Node *node) {
    return always_transfers(node, 1);
}

static int memory_return(Type type) {
    return aggregate_type(type) && types[type].size > 16;
}

enum { ABI_NONE, ABI_SSE, ABI_INTEGER };

typedef struct {
    int classes[2];
    int chunks;
} AbiLayout;

static void classify_abi(Type type, int offset, AbiLayout *layout) {
    TypeInfo *info = &types[type];
    // Even a very long array of empty records contributes no ABI classes.
    if (!info->size) return;
    if (info->kind == TYPE_STRUCT) {
        for (Field *field = info->fields; field; field = field->next)
            classify_abi(field->type, offset + field->offset, layout);
    } else if (info->kind == TYPE_ARRAY) {
        for (int i = 0; i < info->length; i++)
            classify_abi(info->element, offset + i * types[info->element].size, layout);
    } else if (info->kind == TYPE_UNION) {
        classify_abi(info->tag_type, offset, layout);
        for (Variant *variant = info->variants; variant; variant = variant->next)
            classify_abi(variant->type, offset + info->payload_offset, layout);
    } else {
        int classification = float_type(type) ? ABI_SSE : ABI_INTEGER;
        for (int byte = offset; byte < offset + info->size; byte++)
            if (layout->classes[byte / 8] < classification) layout->classes[byte / 8] = classification;
    }
}

static AbiLayout abi_layout(Type type) {
    AbiLayout layout = {{ABI_NONE, ABI_NONE}, 0};
    if (types[type].size <= 16) {
        layout.chunks = (types[type].size + 7) / 8;
        classify_abi(type, 0, &layout);
    }
    return layout;
}

static int assign_registers(Parameter *parameter, int *integers, int *vectors) {
    if (types[parameter->type].size > 16) return 0;
    AbiLayout layout = abi_layout(parameter->type);
    int integer_count = 0, vector_count = 0;
    for (int i = 0; i < layout.chunks; i++) {
        integer_count += layout.classes[i] == ABI_INTEGER;
        vector_count += layout.classes[i] == ABI_SSE;
    }
    if (*integers + integer_count > 6 || *vectors + vector_count > 8) return 0;
    for (int i = 0; i < layout.chunks; i++) {
        parameter->registers[i] = -1;
        if (layout.classes[i] == ABI_INTEGER) parameter->registers[i] = (*integers)++;
        if (layout.classes[i] == ABI_SSE) parameter->registers[i] = 6 + (*vectors)++;
    }
    return 1;
}

static void assign_parameter_locations(Function *function) {
    int registers = memory_return(function->result) ? 1 : 0;
    int vectors = 0, stack = 0;
    for (Parameter *parameter = function->parameters; parameter; parameter = parameter->next) {
        int size = types[parameter->type].size;
        if (!assign_registers(parameter, &registers, &vectors)) {
            parameter->register_index = -1;
            parameter->stack_offset = stack;
            if (size > INT_MAX - 32 - stack) error_at(parameter->name->span, "argument area too large");
            stack += (size + 7) & ~7;
        } else {
            parameter->register_index = 0;
        }
    }
    function->stack_bytes = stack;
}

static void parse_functions(void) {
    collect_types();
    collect_functions();
    for (Function *function = functions; function; function = function->next)
        assign_parameter_locations(function);
    Function *main_function = NULL;
    for (Function *function = functions; function; function = function->next) {
        if (function->external) continue;
        current_function = function;
        if (is_entry_main(function))
            main_function = function;
        nsyms = 0;
        frame_used = 0;
        peak_bytes = 0;
        if (memory_return(function->result))
            function->return_slot = reserve_storage(pointer_type(function->result, function->name->span), function->name->span);
        for (Parameter *parameter = function->parameters; parameter; parameter = parameter->next) {
            int slot = sym_declare(parameter->name, parameter->type);
            parameter->slot = syms[slot].offset;
        }
        pos = function->body_start;
        function->body = parse_block();
        function->frame_slots = peak_bytes;
        if (function->result != TY_VOID && !always_returns(function->body))
            error_at(function->name->span, "not all paths return a value");
    }
    if (!main_function && !library_mode) error_at(tokens[0].span, "missing main function");
    if (main_function && !library_mode && (main_function->parameter_count || main_function->result != TY_I32))
        error_at(main_function->name->span, "main must have no parameters and return i32");
    current_function = NULL;
}

// The program: a list of statements linked through `next`.
static Node *parse_program(void) {
    skip_newlines();
    int module_program = entry_module && (entry_module->imports || strcmp(entry_module->name, "@entry") != 0);
    if (module_program || peek()->kind == TK_FN || peek()->kind == TK_STRUCT || peek()->kind == TK_UNION || peek()->kind == TK_PUB ||
        peek()->kind == TK_EXTERN || peek()->kind == TK_EXPORT) {
        declaration_mode = 1;
        parse_functions();
        return NULL;
    }
    if (library_mode) {
        if (peek()->kind != TK_EOF) error_at(peek()->span, "library mode requires declarations");
        return NULL;
    }
    Node head = {0};
    Node *tail = &head;
    for (Node *s = parse_statement(); s != NULL; s = parse_statement()) {
        tail->next = s;
        tail = s;
    }
    if (peek()->kind == TK_RBRACE) error_at(peek()->span, "unexpected '}'");
    return head.next;
}

// ---- codegen: tree -> assembly --------------------------------------------
// Post-order walk; every node leaves its result in %eax. Binary ops push the
// left result while the right is evaluated, so an arbitrarily deep right subtree
// can't clobber it. i32 results use 32-bit registers; division widens its
// operands to preserve D3 even for INT_MIN / -1. Shifts take counts in %cl.
static void gen(FILE *out, Node *n);
static int next_label;
static int expression_depth;
static int *loop_labels;
static int *loop_depths;
static const char *argument_registers[] = {"edi", "esi", "edx", "ecx", "r8d", "r9d"};
static const char *wide_registers[] = {"rdi", "rsi", "rdx", "rcx", "r8", "r9"};

static void gen_normalize(FILE *out, Type type) {
    if (type == TY_BOOL) fprintf(out, "    movzbl %%al, %%eax\n");
    if (!integer_type(type) || types[type].size == 8) return;
    int size = types[type].size;
    if (types[type].signed_integer) {
        const char *instruction = size == 1 ? "movsbq" : size == 2 ? "movswq" : "movslq";
        const char *reg = size == 1 ? "al" : size == 2 ? "ax" : "eax";
        fprintf(out, "    %s %%%s, %%rax\n", instruction, reg);
    } else {
        const char *instruction = size == 1 ? "movzbl" : size == 2 ? "movzwl" : "mov";
        const char *reg = size == 1 ? "al" : size == 2 ? "ax" : "eax";
        fprintf(out, "    %s %%%s, %%eax\n", instruction, reg);
    }
}

static void gen_division(FILE *out, Type type, int remainder) {
    int label = next_label++;
    if (!types[type].signed_integer) {
        fprintf(out, "    xor %%edx, %%edx\n    div %%rcx\n");
    } else {
        if (types[type].size == 8) {
            fprintf(out, "    cmp $-1, %%rcx\n    jne .Ldivide%d\n", label);
            fprintf(out, "    movabs $9223372036854775808, %%r11\n    cmp %%r11, %%rax\n");
            fprintf(out, "    jne .Ldivide%d\n", label);
            if (remainder) fprintf(out, "    xor %%eax, %%eax\n");
            fprintf(out, "    jmp .Ldivision_done%d\n.Ldivide%d:\n", label, label);
        }
        fprintf(out, "    cqto\n    idiv %%rcx\n");
    }
    if (remainder) fprintf(out, "    mov %%rdx, %%rax\n");
    if (types[type].signed_integer && types[type].size == 8)
        fprintf(out, ".Ldivision_done%d:\n", label);
}

static void push_result(FILE *out) {
    fprintf(out, "    push %%rax\n");
    expression_depth++;
}

static void gen_assert(FILE *out, const char *condition) {
    int label = next_label++;
    fprintf(out, "    j%s .Lbounds%d\n    ud2\n.Lbounds%d:\n", condition, label, label);
}

static void gen_guard(FILE *out, const char *condition) {
    if (!release_mode) gen_assert(out, condition);
}

// Capture the descriptor before an index or bound can mutate its source.
static void gen_sequence(FILE *out, Node *node) {
    gen(out, node);
    if (types[node->type].kind == TYPE_SLICE)
        fprintf(out, "    mov 8(%%rax), %%rdx\n    mov (%%rax), %%rax\n");
    else fprintf(out, "    mov $%d, %%edx\n", types[node->type].length);
}

static void gen_index_address(FILE *out, Node *node) {
    gen_sequence(out, node->lhs);
    push_result(out);
    fprintf(out, "    mov %%rdx, %%rax\n");
    push_result(out);
    gen(out, node->rhs);
    fprintf(out, "    pop %%rdx\n    pop %%rcx\n");
    expression_depth -= 2;
    if (!release_mode) {
        if (types[node->rhs->type].signed_integer) {
            fprintf(out, "    test %%rax, %%rax\n");
            gen_guard(out, "ns");
        }
        fprintf(out, "    cmp %%rdx, %%rax\n");
        gen_guard(out, "b");
    }
    fprintf(out, "    imul $%d, %%rax, %%rax\n    add %%rcx, %%rax\n", types[node->type].size);
}

static void gen_slice(FILE *out, Node *node) {
    gen_sequence(out, node->lhs);
    push_result(out);
    fprintf(out, "    mov %%rdx, %%rax\n");
    push_result(out);
    if (node->rhs) gen(out, node->rhs);
    else fprintf(out, "    xor %%eax, %%eax\n");
    push_result(out);
    if (node->alternative) gen(out, node->alternative);
    else fprintf(out, "    mov 8(%%rsp), %%rax\n");
    fprintf(out, "    pop %%rcx\n    pop %%rdx\n    pop %%rsi\n");
    expression_depth -= 3;
    if (!release_mode) {
        if (node->rhs && types[node->rhs->type].signed_integer) {
            fprintf(out, "    test %%rcx, %%rcx\n");
            gen_guard(out, "ns");
        }
        if (node->alternative && types[node->alternative->type].signed_integer) {
            fprintf(out, "    test %%rax, %%rax\n");
            gen_guard(out, "ns");
        }
        fprintf(out, "    cmp %%rdx, %%rax\n");
        gen_guard(out, "be");
        fprintf(out, "    cmp %%rax, %%rcx\n");
        gen_guard(out, "be");
    }
    fprintf(out, "    sub %%rcx, %%rax\n    mov %%rax, %d(%%rbp)\n", -node->slot + 8);
    fprintf(out, "    imul $%d, %%rcx, %%rcx\n    add %%rsi, %%rcx\n", types[types[node->type].element].size);
    fprintf(out, "    mov %%rcx, %d(%%rbp)\n    lea %d(%%rbp), %%rax\n", -node->slot, -node->slot);
}

static void gen_address(FILE *out, Node *node) {
    if (node->kind == ND_VAR) fprintf(out, "    lea %d(%%rbp), %%rax\n", -node->slot);
    else if (node->kind == ND_INDEX) gen_index_address(out, node);
    else {
        gen(out, node->lhs);
        if (node->kind == ND_FIELD && node->val) fprintf(out, "    add $%ld, %%rax\n", node->val);
    }
}

static void gen_load(FILE *out, Type type) {
    if (aggregate_type(type) || type == TY_VOID) return;
    int size = types[type].size;
    int sign = types[type].signed_integer;
    if (size == 1) fprintf(out, "    %s (%%rax), %%%s\n", sign ? "movsbq" : "movzbl", sign ? "rax" : "eax");
    else if (size == 2) fprintf(out, "    %s (%%rax), %%%s\n", sign ? "movswq" : "movzwl", sign ? "rax" : "eax");
    else if (size == 4 && sign) fprintf(out, "    movslq (%%rax), %%rax\n");
    else fprintf(out, "    mov (%%rax), %%%s\n", size == 8 ? "rax" : "eax");
}

static void gen_store(FILE *out, Type type) {
    if (type == TY_VOID) return;
    if (aggregate_type(type)) {
        fprintf(out, "    mov %%rax, %%rsi\n    mov %%rdi, %%rax\n");
        fprintf(out, "    mov $%d, %%ecx\n    rep movsb\n", types[type].size);
        return;
    }
    int size = types[type].size;
    const char *reg = size == 1 ? "al" : size == 2 ? "ax" : size == 8 ? "rax" : "eax";
    fprintf(out, "    mov %%%s, (%%rdi)\n", reg);
}

// Pack only the object's bytes; the last ABI eightbyte may be partial.
static void gen_load_chunk(FILE *out, const char *base, int offset, int bytes, const char *reg) {
    fprintf(out, "    xor %%%s, %%%s\n", reg, reg);
    for (int i = bytes - 1; i >= 0; i--) {
        fprintf(out, "    shl $8, %%%s\n", reg);
        fprintf(out, "    movzbl %d(%%%s), %%r11d\n", offset + i, base);
        fprintf(out, "    or %%r11, %%%s\n", reg);
    }
}

static void gen_store_chunk(FILE *out, const char *base, int offset, int bytes, const char *reg) {
    fprintf(out, "    mov %%%s, %%r11\n", reg);
    for (int i = 0; i < bytes; i++) {
        fprintf(out, "    mov %%r11b, %d(%%%s)\n", offset + i, base);
        fprintf(out, "    shr $8, %%r11\n");
    }
}

static void gen_argument_register(FILE *out, Node *argument, Parameter *parameter) {
    int reg = parameter->registers[0];
    if (!aggregate_type(argument->type) && !float_type(argument->type)) {
        int size = types[argument->type].size;
        int sign = types[argument->type].signed_integer;
        const char *instruction = size == 1 ? (sign ? "movsbl" : "movzbl") :
            size == 2 ? (sign ? "movswl" : "movzwl") : "mov";
        fprintf(out, "    %s %d(%%rbp), %%%s\n", instruction, -argument->slot,
                size == 8 ? wide_registers[reg] : argument_registers[reg]);
        return;
    }
    int size = types[argument->type].size;
    for (int offset = 0; offset < size; offset += 8) {
        reg = parameter->registers[offset / 8];
        if (reg < 0) continue;
        int bytes = size - offset > 8 ? 8 : size - offset;
        gen_load_chunk(out, "rbp", -argument->slot + offset, bytes, reg < 6 ? wide_registers[reg] : "r10");
        if (reg >= 6) fprintf(out, "    movq %%r10, %%xmm%d\n", reg - 6);
    }
}

static void gen_call_arguments(FILE *out, Node *node) {
    Parameter *parameter = node->function->parameters;
    for (Node *argument = node->lhs; argument; argument = argument->next, parameter = parameter->next) {
        if (parameter->register_index >= 0) continue;
        fprintf(out, "    lea %d(%%rbp), %%rax\n", -argument->slot);
        gen_load(out, argument->type);
        fprintf(out, "    lea %d(%%rsp), %%rdi\n", parameter->stack_offset);
        gen_store(out, argument->type);
    }
    parameter = node->function->parameters;
    for (Node *argument = node->lhs; argument; argument = argument->next, parameter = parameter->next)
        if (parameter->register_index >= 0) gen_argument_register(out, argument, parameter);
    if (memory_return(node->type)) fprintf(out, "    lea %d(%%rbp), %%rdi\n", -node->slot);
}

static void gen_call_result(FILE *out, Node *node) {
    if (!aggregate_type(node->type)) {
        if (float_type(node->type)) fprintf(out, "    %s %%xmm0, %%%s\n",
            node->type == TY_F32 ? "movd" : "movq", node->type == TY_F32 ? "eax" : "rax");
        gen_normalize(out, node->type);
        return;
    }
    int size = types[node->type].size;
    if (!memory_return(node->type)) {
        AbiLayout layout = abi_layout(node->type);
        int integers = 0, vectors = 0;
        for (int i = 0; i < layout.chunks; i++) {
            int bytes = size - i * 8 > 8 ? 8 : size - i * 8;
            if (layout.classes[i] == ABI_NONE) continue;
            const char *reg = integers ? "rdx" : "rax";
            if (layout.classes[i] == ABI_SSE) {
                fprintf(out, "    movq %%xmm%d, %%r10\n", vectors++);
                reg = "r10";
            } else integers++;
            gen_store_chunk(out, "rbp", -node->slot + i * 8, bytes, reg);
        }
    }
    fprintf(out, "    lea %d(%%rbp), %%rax\n", -node->slot);
}

static void gen_call(FILE *out, Node *node) {
    for (Node *argument = node->lhs; argument; argument = argument->next) {
        gen(out, argument->lhs);
        fprintf(out, "    lea %d(%%rbp), %%rdi\n", -argument->slot);
        gen_store(out, argument->type);
    }
    int original_depth = expression_depth;
    int stack_slots = node->function->stack_bytes / 8;
    int padding = (original_depth + stack_slots) & 1;
    int allocated = (stack_slots + padding) * 8;
    if (allocated) fprintf(out, "    sub $%d, %%rsp\n", allocated);
    expression_depth += stack_slots + padding;
    gen_call_arguments(out, node);
    if (node->function->external)
        fprintf(out, "    call %.*s@PLT\n", node->function->name->span.len, node->function->name->text);
    else fprintf(out, "    call .Lfunction%d\n", node->function->identifier);
    if (allocated) fprintf(out, "    add $%d, %%rsp\n", allocated);
    expression_depth = original_depth;
    gen_call_result(out, node);
}

static void gen_cleanup(FILE *out, Cleanup *cleanup) {
    for (; cleanup; cleanup = cleanup->next) gen(out, cleanup->call);
}

static void gen_return_registers(FILE *out, Type type) {
    AbiLayout layout = abi_layout(type);
    int integers = 0, vectors = 0;
    fprintf(out, "    mov %%rax, %%r10\n");
    for (int i = 0; i < layout.chunks; i++) {
        if (layout.classes[i] == ABI_NONE) continue;
        int bytes = types[type].size - i * 8 > 8 ? 8 : types[type].size - i * 8;
        const char *reg = integers ? "rdx" : "rax";
        if (layout.classes[i] == ABI_SSE) reg = "r9";
        else integers++;
        gen_load_chunk(out, "r10", i * 8, bytes, reg);
        if (layout.classes[i] == ABI_SSE) fprintf(out, "    movq %%r9, %%xmm%d\n", vectors++);
    }
}

static void gen_return(FILE *out, Node *node) {
    if (node->lhs) gen(out, node->lhs);
    Type type = node->function->result;
    if (node->cleanup) {
        if (type != TY_VOID) {
            fprintf(out, "    lea %d(%%rbp), %%rdi\n", -node->slot);
            gen_store(out, type);
        }
        gen_cleanup(out, node->cleanup);
        if (type != TY_VOID) {
            fprintf(out, "    lea %d(%%rbp), %%rax\n", -node->slot);
            gen_load(out, type);
        }
    }
    if (memory_return(type)) {
        fprintf(out, "    mov %d(%%rbp), %%rdi\n", -node->function->return_slot);
        gen_store(out, type);
    } else if (aggregate_type(type)) {
        gen_return_registers(out, type);
    } else if (float_type(type)) {
        fprintf(out, "    %s %%%s, %%xmm0\n", type == TY_F32 ? "movd" : "movq",
                type == TY_F32 ? "eax" : "rax");
    }
    fprintf(out, "    jmp .Lreturn%d\n", node->function->identifier);
}

static void gen_literal(FILE *out, Node *node) {
    fprintf(out, "    lea %d(%%rbp), %%rdi\n    xor %%eax, %%eax\n", -node->slot);
    fprintf(out, "    mov $%d, %%ecx\n    rep stosb\n", types[node->type].size);
    for (Node *item = node->lhs; item; item = item->next) {
        fprintf(out, "    lea %ld(%%rbp), %%rax\n", -node->slot + item->val);
        push_result(out);
        gen(out, item->lhs);
        fprintf(out, "    pop %%rdi\n");
        expression_depth--;
        gen_store(out, item->type);
    }
    fprintf(out, "    lea %d(%%rbp), %%rax\n", -node->slot);
}

static void gen_binary(FILE *out, Node *node);

// Two typed views can partially overlap. Copy backwards only if writing
// forwards would overwrite unread source bytes, then restore the SysV DF.
static void gen_assignment_store(FILE *out, Type type) {
    int size = types[type].size;
    if (!aggregate_type(type) || size < 2) {
        gen_store(out, type);
        return;
    }
    int label = next_label++;
    fprintf(out, "    mov %%rax, %%rsi\n    mov %%rdi, %%rax\n");
    fprintf(out, "    mov $%d, %%ecx\n    mov %%rdi, %%rdx\n    sub %%rsi, %%rdx\n", size);
    fprintf(out, "    cmp %%rcx, %%rdx\n    jae .Lcopy%d\n", label);
    fprintf(out, "    lea -1(%%rsi,%%rcx), %%rsi\n    lea -1(%%rdi,%%rcx), %%rdi\n    std\n");
    fprintf(out, ".Lcopy%d:\n    rep movsb\n    cld\n", label);
}

static void gen_assignment(FILE *out, Node *node) {
    gen_address(out, node->lhs);
    push_result(out);
    if (node->kind == ND_COMPOUND) {
        gen_load(out, node->type);
        push_result(out);
    }
    gen(out, node->rhs);
    if (node->kind == ND_COMPOUND) {
        fprintf(out, "    mov %%rax, %%rcx\n    pop %%rax\n");
        expression_depth--;
        Node operation = *node;
        operation.kind = (NodeKind)node->val;
        gen_binary(out, &operation);
    }
    fprintf(out, "    pop %%rdi\n");
    expression_depth--;
    gen_assignment_store(out, node->type);
}

static void gen_string(FILE *out, Node *node) {
    fprintf(out, "    lea .Lstring%ld(%%rip), %%rax\n", node->val);
    fprintf(out, "    mov %%rax, %d(%%rbp)\n", -node->slot);
    fprintf(out, "    movq $%ld, %d(%%rbp)\n", node->literal->val, -node->slot + 8);
    fprintf(out, "    lea %d(%%rbp), %%rax\n", -node->slot);
}

static void gen_result_tag(FILE *out, Type type) {
    int label = next_label++;
    int size = types[types[type].tag_type].size;
    fprintf(out, "    %s (%%rax), %%edx\n", size == 1 ? "movzbl" : size == 2 ? "movzwl" : "mov");
    fprintf(out, "    cmp $%d, %%edx\n    jb .Lresult_tag%d\n    ud2\n.Lresult_tag%d:\n",
            types[type].variant_count, label, label);
}

static void gen_error_conversion(FILE *out, Node *node) {
    Type source = node->lhs->type;
    Type error = is_error_result(node->type) ? types[node->type].error_type : node->type;
    gen(out, node->lhs);
    gen_result_tag(out, source);
    fprintf(out, "    mov %%rax, %%r10\n");
    if (node->val) fprintf(out, "    add $%ld, %%edx\n", node->val);
    fprintf(out, "    lea %d(%%rbp), %%rdi\n    xor %%eax, %%eax\n", -node->slot);
    fprintf(out, "    mov $%d, %%ecx\n    rep stosb\n", types[node->type].size);
    int tag_size = types[types[node->type].tag_type].size;
    fprintf(out, "    mov %%%s, %d(%%rbp)\n", tag_size == 1 ? "dl" : tag_size == 2 ? "dx" : "edx", -node->slot);
    fprintf(out, "    lea %d(%%r10), %%rsi\n", types[source].payload_offset);
    fprintf(out, "    lea %d(%%rbp), %%rdi\n", -node->slot + types[node->type].payload_offset);
    fprintf(out, "    mov $%d, %%ecx\n    rep movsb\n", types[error].size - types[error].payload_offset);
    fprintf(out, "    lea %d(%%rbp), %%rax\n", -node->slot);
}

static void gen_error_handling(FILE *out, Node *node) {
    int label = next_label++;
    Type source = node->lhs->type;
    gen(out, node->lhs);
    fprintf(out, "    lea %d(%%rbp), %%rdi\n", -node->slot);
    gen_store(out, source);
    gen_result_tag(out, source);
    fprintf(out, "    test %%edx, %%edx\n    jne .Lerror%d\n", label);
    fprintf(out, "    add $%d, %%rax\n", types[source].payload_offset);
    gen_load(out, node->type);
    fprintf(out, "    jmp .Lerror_done%d\n.Lerror%d:\n", label, label);
    gen(out, node->rhs);
    fprintf(out, ".Lerror_done%d:\n", label);
}

static void gen_tagged(FILE *out, Node *node) {
    gen(out, node->lhs);
    push_result(out);
    fprintf(out, "    lea %d(%%rbp), %%rdi\n    xor %%eax, %%eax\n", -node->slot);
    fprintf(out, "    mov $%d, %%ecx\n    rep stosb\n    pop %%rax\n", types[node->type].size);
    expression_depth--;
    fprintf(out, "    lea %d(%%rbp), %%rdi\n", -node->slot + types[node->type].payload_offset);
    gen_store(out, node->lhs->type);
    int tag_size = types[types[node->type].tag_type].size;
    fprintf(out, "    mov%s $%ld, %d(%%rbp)\n", tag_size == 1 ? "b" : tag_size == 2 ? "w" : "l", node->val, -node->slot);
    fprintf(out, "    lea %d(%%rbp), %%rax\n", -node->slot);
}

static void gen_optional_presence(FILE *out, Type type) {
    if (optional_pointer(type)) {
        fprintf(out, "    test %%rax, %%rax\n");
        return;
    }
    int label = next_label++;
    fprintf(out, "    movzbl (%%rax), %%edx\n    cmp $2, %%edx\n");
    fprintf(out, "    jb .Loptional_tag%d\n    ud2\n.Loptional_tag%d:\n", label, label);
    fprintf(out, "    test %%edx, %%edx\n");
}

static void gen_unwrapped(FILE *out, Type type) {
    if (optional_pointer(type)) return;
    fprintf(out, "    add $%d, %%rax\n", types[type].payload_offset);
    gen_load(out, types[type].element);
}

static const char *float_suffix(Type type) {
    return type == TY_F32 ? "ss" : "sd";
}

static void gen_float_input(FILE *out, Type type) {
    fprintf(out, "    %s %%%s, %%xmm0\n", type == TY_F32 ? "movd" : "movq",
            type == TY_F32 ? "eax" : "rax");
}

static void gen_float_output(FILE *out, Type type) {
    fprintf(out, "    %s %%xmm0, %%%s\n", type == TY_F32 ? "movd" : "movq",
            type == TY_F32 ? "eax" : "rax");
}

static void gen_integer_to_float(FILE *out, Type source, Type target) {
    int label = next_label++;
    int wide_unsigned = source == TY_U64;
    if (wide_unsigned) {
        fprintf(out, "    test %%rax, %%rax\n    jns .Lfloat_low%d\n", label);
        fprintf(out, "    mov %%rax, %%rcx\n    and $1, %%ecx\n    shr %%rax\n    or %%rcx, %%rax\n");
        fprintf(out, "    cvtsi2%sq %%rax, %%xmm0\n", float_suffix(target));
        fprintf(out, "    add%s %%xmm0, %%xmm0\n    jmp .Lfloat_cast%d\n.Lfloat_low%d:\n",
                float_suffix(target), label, label);
    }
    fprintf(out, "    cvtsi2%sq %%rax, %%xmm0\n", float_suffix(target));
    if (wide_unsigned) fprintf(out, ".Lfloat_cast%d:\n", label);
}

static void gen_float_bound(FILE *out, Type type, int power, int negative) {
    double bound = negative ? -1.0 : 1.0;
    for (int i = 0; i < power; i++) bound *= 2.0;
    uint64_t bits = 0;
    if (type == TY_F32) {
        float narrow = (float)bound;
        uint32_t word;
        memcpy(&word, &narrow, sizeof(word));
        bits = word;
    } else memcpy(&bits, &bound, sizeof(bits));
    fprintf(out, "    movabs $%" PRIu64 ", %%r11\n    movq %%r11, %%xmm1\n", bits);
}

static void gen_float_to_integer(FILE *out, Type source, Type target) {
    int sign = types[target].signed_integer;
    int power = types[target].size * 8 - sign;
    fprintf(out, "    ucomi%s %%xmm0, %%xmm0\n", float_suffix(source));
    gen_assert(out, "np");
    if (sign) gen_float_bound(out, source, power, 1);
    else fprintf(out, "    pxor %%xmm1, %%xmm1\n");
    fprintf(out, "    ucomi%s %%xmm1, %%xmm0\n", float_suffix(source));
    gen_assert(out, "ae");
    gen_float_bound(out, source, power, 0);
    fprintf(out, "    ucomi%s %%xmm1, %%xmm0\n", float_suffix(source));
    gen_assert(out, "b");
    if (target == TY_U64) {
        int label = next_label++;
        gen_float_bound(out, source, 63, 0);
        fprintf(out, "    ucomi%s %%xmm1, %%xmm0\n    jb .Luint_low%d\n", float_suffix(source), label);
        fprintf(out, "    sub%s %%xmm1, %%xmm0\n    cvtt%s2siq %%xmm0, %%rax\n",
                float_suffix(source), float_suffix(source));
        fprintf(out, "    btc $63, %%rax\n    jmp .Luint_done%d\n.Luint_low%d:\n", label, label);
        fprintf(out, "    cvtt%s2siq %%xmm0, %%rax\n.Luint_done%d:\n", float_suffix(source), label);
    } else fprintf(out, "    cvtt%s2siq %%xmm0, %%rax\n", float_suffix(source));
}

static void gen_cast(FILE *out, Node *node) {
    Type source = node->lhs->type, target = node->type;
    gen(out, node->lhs);
    if (float_type(source)) {
        gen_float_input(out, source);
        if (target == TY_BOOL) {
            fprintf(out, "    pxor %%xmm1, %%xmm1\n    ucomi%s %%xmm1, %%xmm0\n", float_suffix(source));
            fprintf(out, "    setne %%al\n    setp %%cl\n    or %%cl, %%al\n");
        } else if (!float_type(target)) gen_float_to_integer(out, source, target);
        else if (source != target)
            fprintf(out, "    cvt%s2%s %%xmm0, %%xmm0\n", float_suffix(source), float_suffix(target));
    } else if (float_type(target)) gen_integer_to_float(out, source, target);
    else if (target == TY_BOOL) fprintf(out, "    test %%rax, %%rax\n    setne %%al\n");
    if (float_type(target)) gen_float_output(out, target);
    gen_normalize(out, target);
}

static void gen_optional(FILE *out, Node *node) {
    gen(out, node->lhs);
    if (node->kind == ND_UNWRAP && release_mode) {
        gen_unwrapped(out, node->lhs->type);
        return;
    }
    int label = next_label++;
    gen_optional_presence(out, node->lhs->type);
    fprintf(out, "    jne .Loptional%d\n", label);
    if (node->kind == ND_ORELSE) gen(out, node->rhs);
    else fprintf(out, "    ud2\n");
    fprintf(out, "    jmp .Loptional_end%d\n.Loptional%d:\n", label, label);
    gen_unwrapped(out, node->lhs->type);
    fprintf(out, ".Loptional_end%d:\n", label);
}

static int gen_value(FILE *out, Node *node) {
    if (node->kind == ND_NUM || node->kind == ND_CONFIG) {
        fprintf(out, "    movabs $%" PRIu64 ", %%rax\n", node->number);
        gen_normalize(out, node->type);
    } else if (node->kind == ND_CAST) {
        gen_cast(out, node);
    } else if (node->kind == ND_DISCARD) {
        gen(out, node->lhs);
    } else if (node->kind == ND_ERROR_CAST) {
        gen_error_conversion(out, node);
    } else if (node->kind == ND_TAGGED) {
        gen_tagged(out, node);
    } else if (node->kind == ND_TRY || node->kind == ND_HANDLE) {
        gen_error_handling(out, node);
    } else if (node->kind == ND_ORELSE || node->kind == ND_UNWRAP) {
        gen_optional(out, node);
    } else if (node->kind == ND_NOTHING) {
        if (aggregate_type(node->type)) gen_literal(out, node);
        else fprintf(out, "    xor %%eax, %%eax\n");
    } else if (node->kind == ND_OPTIONAL_TEST) {
        gen(out, node->lhs);
        gen_optional_presence(out, node->lhs->type);
        fprintf(out, "    set%s %%al\n    movzbl %%al, %%eax\n", node->val == ND_EQ ? "e" : "ne");
    } else if (node->kind == ND_VAR || node->kind == ND_DEREF || node->kind == ND_FIELD) {
        gen_address(out, node);
        gen_load(out, node->type);
    } else if (node->kind == ND_ADDRESS) {
        gen_address(out, node->lhs);
    } else if (node->kind == ND_ASSIGN || node->kind == ND_COMPOUND) {
        gen_assignment(out, node);
    } else if (node->kind == ND_LITERAL) {
        gen_literal(out, node);
    } else if (node->kind == ND_SLICE) {
        gen_slice(out, node);
    } else if (node->kind == ND_STRING) {
        gen_string(out, node);
    } else if (node->kind == ND_INDEX) {
        gen_address(out, node);
        gen_load(out, node->type);
    } else if (node->kind == ND_LENGTH || node->kind == ND_ARRAY_PTR) {
        gen(out, node->lhs);
        if (types[node->lhs->type].kind == TYPE_SLICE)
            fprintf(out, "    mov %d(%%rax), %%rax\n", node->kind == ND_LENGTH ? 8 : 0);
        else if (node->kind == ND_LENGTH) fprintf(out, "    mov $%ld, %%eax\n", node->val);
    } else {
        return 0;
    }
    return 1;
}

static void gen_block(FILE *out, Node *block) {
    for (Node *statement = block->lhs; statement; statement = statement->next)
        gen(out, statement);
    gen_cleanup(out, block->cleanup);
}

static void gen_if(FILE *out, Node *node) {
    int label = next_label++;
    gen(out, node->lhs);
    if (node->slot) gen_optional_presence(out, node->lhs->type);
    else fprintf(out, "    test %%eax, %%eax\n");
    fprintf(out, "    je .Lelse%d\n", label);
    if (node->slot) {
        gen_unwrapped(out, node->lhs->type);
        fprintf(out, "    lea %d(%%rbp), %%rdi\n", -node->slot);
        gen_store(out, types[node->lhs->type].element);
    }
    gen(out, node->rhs);
    fprintf(out, "    jmp .Lendif%d\n.Lelse%d:\n", label, label);
    if (node->alternative) gen(out, node->alternative);
    fprintf(out, ".Lendif%d:\n    mov $0, %%eax\n", label);
}

static void gen_switch(FILE *out, Node *node) {
    int label = next_label++;
    gen(out, node->lhs);
    fprintf(out, "    lea %d(%%rbp), %%rdi\n", -node->slot);
    gen_store(out, node->lhs->type);
    if (optional_pointer(node->lhs->type))
        fprintf(out, "    test %%rax, %%rax\n    setne %%al\n    movzbl %%al, %%eax\n");
    else gen_load(out, types[node->lhs->type].tag_type);
    fprintf(out, "    cmp $%d, %%eax\n    jb .Ltag%d\n    ud2\n.Ltag%d:\n",
            types[node->lhs->type].variant_count, label, label);
    Node *otherwise = NULL;
    for (Node *arm = node->rhs; arm; arm = arm->next) {
        arm->val = next_label++;
        if (arm->variant)
            fprintf(out, "    cmp $%d, %%eax\n    je .Lcase%ld\n", arm->variant->tag, arm->val);
        else otherwise = arm;
    }
    if (otherwise) fprintf(out, "    jmp .Lcase%ld\n", otherwise->val);
    else fprintf(out, "    ud2\n");
    for (Node *arm = node->rhs; arm; arm = arm->next) {
        fprintf(out, ".Lcase%ld:\n", arm->val);
        if (arm->slot) {
            fprintf(out, "    lea %d(%%rbp), %%rax\n", -node->slot + types[node->lhs->type].payload_offset);
            gen_load(out, arm->variant->type);
            fprintf(out, "    lea %d(%%rbp), %%rdi\n", -arm->slot);
            gen_store(out, arm->variant->type);
        }
        gen(out, arm->lhs);
        fprintf(out, "    jmp .Lswitch_end%d\n", label);
    }
    fprintf(out, ".Lswitch_end%d:\n    mov $0, %%eax\n", label);
}

static void gen_while(FILE *out, Node *node) {
    int previous_label = loop_labels[node->slot];
    int previous_depth = loop_depths[node->slot];
    int label = next_label++;
    loop_labels[node->slot] = label;
    loop_depths[node->slot] = expression_depth;
    fprintf(out, ".Lhead%d:\n", label);
    gen(out, node->lhs);
    fprintf(out, "    test %%eax, %%eax\n    je .Lendloop%d\n", label);
    gen(out, node->rhs);
    fprintf(out, ".Lstep%d:\n", label);
    if (node->alternative) gen(out, node->alternative);
    fprintf(out, "    jmp .Lhead%d\n.Lendloop%d:\n", label, label);
    fprintf(out, "    mov $0, %%eax\n");
    loop_labels[node->slot] = previous_label;
    loop_depths[node->slot] = previous_depth;
}

static void gen_logical(FILE *out, Node *node) {
    int label = next_label++;
    gen(out, node->lhs);
    fprintf(out, "    test %%eax, %%eax\n");
    fprintf(out, "    %s .Llogic%d\n", node->kind == ND_LOGAND ? "je" : "jne", label);
    gen(out, node->rhs);
    fprintf(out, ".Llogic%d:\n", label);
}

static void gen_float_binary(FILE *out, Node *node) {
    Type type = node->lhs->type;
    gen_float_input(out, type);
    fprintf(out, "    %s %%%s, %%xmm1\n", type == TY_F32 ? "movd" : "movq",
            type == TY_F32 ? "ecx" : "rcx");
    const char *operation = node->kind == ND_ADD ? "add" : node->kind == ND_SUB ? "sub" :
        node->kind == ND_MUL ? "mul" : node->kind == ND_DIV ? "div" : NULL;
    if (operation) {
        fprintf(out, "    %s%s %%xmm1, %%xmm0\n", operation, float_suffix(type));
        gen_float_output(out, type);
    } else {
        const char *condition = node->kind == ND_LT ? "b" : node->kind == ND_GT ? "a" :
            node->kind == ND_LE ? "be" : node->kind == ND_GE ? "ae" : node->kind == ND_EQ ? "e" : "ne";
        fprintf(out, "    ucomi%s %%xmm1, %%xmm0\n    set%s %%al\n", float_suffix(type), condition);
        if (node->kind == ND_LT || node->kind == ND_LE || node->kind == ND_EQ)
            fprintf(out, "    setnp %%dl\n    and %%dl, %%al\n");
        if (node->kind == ND_NE) fprintf(out, "    setp %%dl\n    or %%dl, %%al\n");
        fprintf(out, "    movzbl %%al, %%eax\n");
    }
}

static void gen_binary(FILE *out, Node *node) {
    Type operand = node->lhs->type;
    if (float_type(operand)) { gen_float_binary(out, node); return; }
    const char *left = types[operand].size == 8 ? "rax" : "eax";
    const char *right = types[operand].size == 8 ? "rcx" : "ecx";
    switch (node->kind) {
        case ND_ADD: fprintf(out, "    add %%%s, %%%s\n", right,left); break;
        case ND_SUB: fprintf(out, "    sub %%%s, %%%s\n", right,left); break;
        case ND_MUL: fprintf(out, "    imul %%%s, %%%s\n", right,left); break;
        case ND_DIV: gen_division(out, operand, 0); break;
        case ND_MOD: gen_division(out, operand, 1); break;
        case ND_AND: fprintf(out, "    and %%%s, %%%s\n", right,left); break;
        case ND_OR:  fprintf(out, "    or %%%s, %%%s\n", right,left); break;
        case ND_XOR: fprintf(out, "    xor %%%s, %%%s\n", right,left); break;
        case ND_SHL: case ND_SHR:
            if (types[operand].size < 4) fprintf(out, "    and $%d, %%ecx\n", types[operand].size*8-1);
            fprintf(out, "    %s %%cl, %%%s\n", node->kind == ND_SHL ? "sal" :
                    types[operand].signed_integer ? "sar" : "shr",left);
            break;
        default: {
            int sign = types[operand].signed_integer;
            const char *condition = node->kind == ND_LT ? "l" :
                node->kind == ND_GT ? "g" : node->kind == ND_LE ? "le" :
                node->kind == ND_GE ? "ge" : node->kind == ND_EQ ? "e" : "ne";
            if (!sign) condition = node->kind == ND_LT ? "b" : node->kind == ND_GT ? "a" :
                node->kind == ND_LE ? "be" : node->kind == ND_GE ? "ae" : condition;
            fprintf(out, "    cmp %%rcx, %%rax\n");
            fprintf(out, "    set%s %%al\n", condition);
            fprintf(out, "    movzbl %%al, %%eax\n");
            break;
        }
    }
    gen_normalize(out, node->type);
}

static void gen_node(FILE *out, Node *n);

static void gen(FILE *out, Node *n) {
    enter_nesting(n->span);
    gen_node(out, n);
    nesting--;
}

static void gen_node(FILE *out, Node *n) {
    if (n->kind == ND_DEFER) return;
    if (gen_value(out, n)) return;
    if (n->kind == ND_CALL) { gen_call(out, n); return; }
    if (n->kind == ND_RETURN) { gen_return(out, n); return; }
    if (n->kind == ND_BLOCK) { gen_block(out, n); return; }
    if (n->kind == ND_IF) { gen_if(out, n); return; }
    if (n->kind == ND_SWITCH) { gen_switch(out, n); return; }
    if (n->kind == ND_WHILE) { gen_while(out, n); return; }
    if (n->kind == ND_BREAK || n->kind == ND_CONTINUE) {
        gen_cleanup(out, n->cleanup);
        int discarded = expression_depth - loop_depths[n->slot];
        if (discarded) fprintf(out, "    add $%d, %%rsp\n", discarded * 8);
        fprintf(out, "    jmp .L%s%d\n", n->kind == ND_BREAK ? "endloop" : "step", loop_labels[n->slot]);
        return;
    }
    switch (n->kind) {
        case ND_NEG:
            gen(out, n->lhs);
            if (float_type(n->type)) fprintf(out, "    btc $%d, %%rax\n", n->type == TY_F32 ? 31 : 63);
            else fprintf(out, "    neg %%rax\n");
            gen_normalize(out, n->type);
            return;
        case ND_NOT:
            gen(out, n->lhs);
            fprintf(out, "    not %%rax\n");
            gen_normalize(out, n->type);
            return;
        case ND_LOGNOT:
            gen(out, n->lhs);
            fprintf(out, "    xor $1, %%eax\n");
            return;
        case ND_LOGAND: case ND_LOGOR:
            gen_logical(out, n);
            return;
        default:
            break;   // binary ops fall through
    }

    // binary
    gen(out, n->lhs);
    push_result(out);
    gen(out, n->rhs);
    fprintf(out, "    mov %%rax, %%rcx\n");
    fprintf(out, "    pop %%rax\n");          // left  -> %eax
    expression_depth--;

    gen_binary(out, n);
}

// The legacy entry has no calls. Function frames and call-site alignment are
// handled separately by gen_function and gen_call.
static int frame_size(void) {
    return (peak_bytes + 15) & ~15;
}

static void gen_register_parameters(FILE *out, Function *function) {
    for (Parameter *parameter = function->parameters; parameter; parameter = parameter->next) {
        if (parameter->register_index < 0) continue;
        int index = parameter->registers[0];
        int offset = -parameter->slot;
        if (!aggregate_type(parameter->type) && !float_type(parameter->type)) {
            static const char *byte_registers[] = {"dil", "sil", "dl", "cl", "r8b", "r9b"};
            static const char *word_registers[] = {"di", "si", "dx", "cx", "r8w", "r9w"};
            int size = types[parameter->type].size;
            const char *reg = size == 1 ? byte_registers[index] : size == 2 ? word_registers[index] :
                size == 8 ? wide_registers[index] : argument_registers[index];
            fprintf(out, "    mov %%%s, %d(%%rbp)\n", reg, offset);
        } else {
            int size = types[parameter->type].size;
            for (int chunk = 0; chunk < size; chunk += 8) {
                index = parameter->registers[chunk / 8];
                if (index < 0) continue;
                int count = size - chunk > 8 ? 8 : size - chunk;
                const char *reg = index < 6 ? wide_registers[index] : "r10";
                if (index >= 6) fprintf(out, "    movq %%xmm%d, %%r10\n", index - 6);
                gen_store_chunk(out, "rbp", offset + chunk, count, reg);
            }
        }
    }
}

static void gen_stack_parameters(FILE *out, Function *function) {
    for (Parameter *parameter = function->parameters; parameter; parameter = parameter->next) {
        if (parameter->register_index >= 0) continue;
        int source = 16 + parameter->stack_offset;
        if (aggregate_type(parameter->type)) {
            fprintf(out, "    lea %d(%%rbp), %%rax\n", source);
        } else {
            fprintf(out, "    mov %d(%%rbp), %%rax\n", source);
        }
        fprintf(out, "    lea %d(%%rbp), %%rdi\n", -parameter->slot);
        gen_store(out, parameter->type);
    }
}

static void gen_function(FILE *out, Function *function) {
    if (function->exported) {
        fprintf(out, "    .globl %.*s\n    .type %.*s, @function\n",
                function->name->span.len, function->name->text, function->name->span.len, function->name->text);
        fprintf(out, "    .set %.*s, .Lfunction%d\n", function->name->span.len,
                function->name->text, function->identifier);
    }
    int bytes = (function->frame_slots + 15) & ~15;
    fprintf(out, ".Lfunction%d:\n    push %%rbp\n    mov %%rsp, %%rbp\n", function->identifier);
    if (bytes) fprintf(out, "    sub $%d, %%rsp\n", bytes);
    if (memory_return(function->result))
        fprintf(out, "    mov %%rdi, %d(%%rbp)\n", -function->return_slot);
    gen_register_parameters(out, function);
    gen_stack_parameters(out, function);
    expression_depth = 0;
    gen(out, function->body);
    fprintf(out, ".Lreturn%d:\n", function->identifier);
    if (function->result == TY_VOID) fprintf(out, "    mov $0, %%eax\n");
    fprintf(out, "    leave\n    ret\n");
}

static void gen_entry(FILE *out, Function *main_function) {
    if (library_mode) return;
    if (c_runtime) {
        fprintf(out, "# link: libc\n");
        if (main_function->exported) return;
        fprintf(out, "    .globl main\n    .type main, @function\nmain:\n");
        fprintf(out, "    push %%rbp\n    mov %%rsp, %%rbp\n");
        fprintf(out, "    call .Lfunction%d\n    pop %%rbp\n    ret\n", main_function->identifier);
    } else {
        fprintf(out, "    .globl _start\n_start:\n    and $-16, %%rsp\n");
        fprintf(out, "    call .Lfunction%d\n", main_function->identifier);
        fprintf(out, "    mov %%eax, %%edi\n    mov $60, %%eax\n    syscall\n");
    }
}

static void gen_functions(FILE *out) {
    Function *main_function = NULL;
    for (Function *function = functions; function; function = function->next) {
        if (function->external) continue;
        gen_function(out, function);
        if (is_entry_main(function))
            main_function = function;
    }
    gen_entry(out, main_function);
    fprintf(out, "    .section .note.GNU-stack,\"\",@progbits\n");
}

static void gen_string_data(FILE *out) {
    if (!string_literals) return;
    // str aliases mutable []u8, so literal storage is writable and static.
    fprintf(out, "    .data\n");
    for (Node *literal = string_literals; literal; literal = literal->literal_next) {
        fprintf(out, ".Lstring%ld:\n", literal->val);
        for (long i = 0; i < literal->literal->val; i++)
            fprintf(out, "    .byte %u\n", (unsigned char)literal->literal->text[i]);
        if (!literal->literal->val) fprintf(out, "    .byte 0\n");
    }
}

static void codegen(FILE *out, Node *program) {
    size_t loop_bytes = (size_t)next_loop * sizeof(int);
    loop_labels = arena_alloc(ast_arena, loop_bytes);
    loop_depths = arena_alloc(ast_arena, loop_bytes);
    memset(loop_labels, 0, loop_bytes);
    memset(loop_depths, 0, loop_bytes);
    fprintf(out, "    .text\n");
    if (declaration_mode || library_mode) {
        gen_functions(out);
        gen_string_data(out);
        return;
    }
    fprintf(out, "    .globl _start\n");
    fprintf(out, "_start:\n");
    fprintf(out, "    push %%rbp\n");
    fprintf(out, "    mov %%rsp, %%rbp\n");
    int n = frame_size();
    if (n > 0) fprintf(out, "    sub $%d, %%rsp\n", n);

    if (program == NULL) {
        fprintf(out, "    mov $0, %%eax\n");   // empty program exits 0
    } else {
        for (Node *s = program; s != NULL; s = s->next) {
            gen(out, s);                       // last statement leaves %eax
        }
    }

    fprintf(out, "    mov %%eax, %%edi\n");     // result -> exit code
    fprintf(out, "    mov $60, %%rax\n");       // syscall 60 = exit
    fprintf(out, "    syscall\n");
    fprintf(out, "    .section .note.GNU-stack,\"\",@progbits\n");
    gen_string_data(out);
}

// ---- reading the source file ----------------------------------------------
static char *read_file(Arena *a, const char *path) {
    FILE *f = fopen(path, "rb");
    if (!f) fatal("cannot open %s", path);

    if (fseek(f, 0, SEEK_END) != 0) fatal("cannot seek %s (not a regular file?)", path);
    long n = ftell(f);
    if (n < 0) fatal("cannot determine size of %s", path);
    // Lines and columns are one-based, including the end-of-file position.
    if (n >= INT_MAX) fatal("source too large: %s", path);
    rewind(f);

    // arena_alloc never returns NULL — it dies loudly on failure — so no check.
    char *buf = arena_alloc(a, (size_t)n + 1);
    if (fread(buf, 1, n, f) != (size_t)n) fatal("read error on %s", path);
    buf[n] = '\0';
    fclose(f);

    // The lexer walks with while(*p); an embedded NUL would silently truncate.
    if (memchr(buf, '\0', (size_t)n) != NULL) {
        fatal("%s contains a NUL byte (not a text source file?)", path);
    }
    return buf;
}

static void add_search_root(const char *path) {
    SearchRoot **tail = &search_roots;
    for (; *tail; tail = &(*tail)->next)
        if (strcmp((*tail)->path, path) == 0) return;
    SearchRoot *root = arena_alloc(ast_arena, sizeof(SearchRoot));
    *root = (SearchRoot){.path = path};
    *tail = root;
}

static char *module_path(const char *name) {
    size_t length = strlen(name);
    char *path = arena_alloc(ast_arena, length + 5);
    for (size_t i = 0; i < length; i++) path[i] = name[i] == '.' ? '/' : name[i];
    memcpy(path + length, ".kln", 5);
    return path;
}

static char *entry_root(Module *module) {
    const char *path = module->path;
    const char *suffix = module_path(module->name);
    size_t length = strlen(path), tail = strlen(suffix);
    if (length >= tail && strcmp(path + length - tail, suffix) == 0 &&
        (length == tail || path[length - tail - 1] == '/')) {
        length -= tail;
        while (length > 1 && path[length - 1] == '/') length--;
        return length ? arena_strndup(path, (int)length) : arena_strndup(".", 1);
    }
    const char *slash = strrchr(path, '/');
    return slash ? arena_strndup(path, slash == path ? 1 : (int)(slash - path)) : arena_strndup(".", 1);
}

static int module_word(const Token *token) {
    return token->text && token->kind != TK_STRING && is_ident_start((unsigned char)token->text[0]);
}

static char *read_module_name(int *cursor) {
    int start = *cursor;
    size_t bytes = 1;
    for (;;) {
        Token *word = &tokens[*cursor];
        if (!module_word(word)) error_at(word->span, "expected module path component");
        bytes += (size_t)word->span.len;
        (*cursor)++;
        if (tokens[*cursor].kind != TK_DOT) break;
        bytes++;
        (*cursor)++;
    }
    char *name = arena_alloc(ast_arena, bytes);
    size_t length = 0;
    for (int i = start; i < *cursor; i++) {
        if (tokens[i].kind == TK_DOT) name[length++] = '.';
        else {
            memcpy(name + length, tokens[i].text, (size_t)tokens[i].span.len);
            length += (size_t)tokens[i].span.len;
        }
    }
    name[length] = '\0';
    return name;
}

static void end_module_directive(int start, int cursor) {
    if (tokens[cursor].kind != TK_NEWLINE) error_at(tokens[cursor].span, "expected end of line after module path");
    for (int i = start; i <= cursor; i++) tokens[i].kind = TK_NEWLINE;
}

static void validate_module_braces(Module *module) {
    int depth = 0;
    for (int i = module->token_start; i < module->token_end; i++) {
        if (tokens[i].kind == TK_LBRACE) depth++;
        else if (tokens[i].kind == TK_RBRACE) {
            if (!depth) error_at(tokens[i].span, "unexpected '}'");
            depth--;
        }
    }
    if (depth) error_at(tokens[module->token_end].span, "expected '}'");
}

static void module_header(Module *module) {
    int cursor = module->token_start;
    while (cursor < module->token_end && tokens[cursor].kind == TK_NEWLINE) cursor++;
    if (tokens[cursor].kind != TK_MODULE) {
        if (module != entry_module) error_at(tokens[cursor].span, "imported file requires a module declaration");
        module->name = arena_strndup("@entry", 6);
        return;
    }
    int start = cursor++;
    char *name = read_module_name(&cursor);
    if (module->name && strcmp(module->name, name) != 0)
        error_at(tokens[start].span, "module declaration does not match import '%s'", module->name);
    module->name = name;
    end_module_directive(start, cursor);
}

static int module_import(Module *module, int start) {
    int cursor = start + 1;
    char *name = read_module_name(&cursor);
    const char *last = strrchr(name, '.');
    char *alias = arena_strndup(last ? last + 1 : name, (int)strlen(last ? last + 1 : name));
    Token probe = {.text = alias, .span = tokens[start].span};
    probe.span.len = (int)strlen(alias);
    if (find_import(module, &probe)) error_at(tokens[start].span, "duplicate import name '%s'", alias);
    Import *import = arena_alloc(ast_arena, sizeof(Import));
    *import = (Import){.name = name, .alias = alias, .span = tokens[start].span};
    Import **tail = &module->imports;
    while (*tail) tail = &(*tail)->next;
    *tail = import;
    end_module_directive(start, cursor);
    return cursor;
}

static void erase_tokens(int first, int end) {
    for (int i = first; i < end; i++) tokens[i].kind = TK_NEWLINE;
}

static void filter_top_if(void) {
    int start = pos;
    advance();
    Node *condition = parse_expr(0);
    uint64_t truth;
    int uses_config = 0;
    if (condition->type != TY_BOOL || !evaluate_config(condition, &truth, &uses_config))
        error_at(condition->span, "module configuration condition must be constant");
    int open = pos;
    skip_raw_block();
    int close = pos - 1;
    int end = pos;
    skip_newlines();
    int otherwise = peek()->kind == TK_ELSE ? pos : -1;
    if (truth) {
        erase_tokens(start, open + 1);
        tokens[close].kind = TK_NEWLINE;
        if (otherwise >= 0) {
            advance();
            if (peek()->kind == TK_IF) skip_raw_if();
            else skip_raw_block();
            erase_tokens(otherwise, pos);
        }
    } else {
        erase_tokens(start, end);
        if (otherwise < 0) return;
        advance();
        tokens[otherwise].kind = TK_NEWLINE;
        if (peek()->kind == TK_IF) {
            enter_nesting(peek()->span);
            filter_top_if();
            nesting--;
        } else {
            open = pos;
            skip_raw_block();
            tokens[open].kind = TK_NEWLINE;
            tokens[pos - 1].kind = TK_NEWLINE;
        }
    }
}

static int configuration_header(int cursor, int limit) {
    for (int i = cursor + 1; i < limit && tokens[i].kind != TK_LBRACE; i++)
        if (tokens[i].kind == TK_CONFIG) return 1;
    return 0;
}

static void filter_module_config(Module *module) {
    int declarations = module != entry_module || strcmp(module->name, "@entry") != 0;
    for (int i = module->token_start; i < module->token_end; i++)
        if (tokens[i].kind == TK_FN || tokens[i].kind == TK_STRUCT || tokens[i].kind == TK_UNION) declarations = 1;
    if (!declarations) return;
    int depth = 0;
    int saved = pos;
    for (int i = module->token_start; i < module->token_end; i++) {
        if (!depth && tokens[i].kind == TK_IF && configuration_header(i, module->token_end)) {
            pos = i;
            filter_top_if();
        } else if (tokens[i].kind == TK_LBRACE) depth++;
        else if (tokens[i].kind == TK_RBRACE && depth) depth--;
    }
    pos = saved;
}

static void scan_module_imports(Module *module) {
    int depth = 0;
    for (int i = module->token_start; i < module->token_end; i++) {
        if (!depth && tokens[i].kind == TK_IMPORT) i = module_import(module, i);
        else if (tokens[i].kind == TK_LBRACE) depth++;
        else if (tokens[i].kind == TK_RBRACE && depth) depth--;
    }
}

static char *find_module_path(Import *import) {
    char *relative = module_path(import->name);
    for (SearchRoot *root = search_roots; root; root = root->next) {
        size_t size = strlen(root->path) + strlen(relative) + 2;
        char *path = arena_alloc(ast_arena, size);
        snprintf(path, size, "%s/%s", root->path, relative);
        FILE *file = fopen(path, "rb");
        if (file) { fclose(file); return path; }
    }
    error_at(import->span, "cannot find module '%s'", import->name);
    return NULL;
}

static void load_module(Module *module);

static void load_import(Import *import) {
    for (Module *module = modules; module; module = module->next) {
        if (!module->name || strcmp(module->name, import->name) != 0) continue;
        if (module->state == 1) error_at(import->span, "import cycle involving '%s'", import->name);
        import->module = module;
        return;
    }
    Module *module = arena_alloc(ast_arena, sizeof(Module));
    *module = (Module){.name = import->name, .path = find_module_path(import), .next = modules};
    modules = module;
    import->module = module;
    enter_nesting(import->span);
    load_module(module);
    nesting--;
}

static void load_module(Module *module) {
    module->state = 1;
    module->source = read_file(ast_arena, module->path);
    src = module->source;
    src_file = module->path;
    lex_module = module;
    module->token_start = ntokens;
    lex();
    module->token_end = ntokens - 1;
    tokens[module->token_end].kind = TK_NEWLINE;
    validate_module_braces(module);
    module_header(module);
    tokens[module->token_end].kind = TK_EOF;
    filter_module_config(module);
    tokens[module->token_end].kind = TK_NEWLINE;
    scan_module_imports(module);
    if (module == entry_module) add_search_root(entry_root(module));
    for (Import *import = module->imports; import; import = import->next) load_import(import);
    module->state = 2;
}

static void load_project(const char *path) {
    entry_module = arena_alloc(ast_arena, sizeof(Module));
    *entry_module = (Module){.path = arena_strndup(path, (int)strlen(path))};
    modules = entry_module;
    load_module(entry_module);
    src = entry_module->source;
    src_file = entry_module->path;
    lex_module = entry_module;
    push_token(TK_EOF, 0, NULL, tokens[entry_module->token_end].span);
}

static void parse_options(int argc, char **argv, const char **in_path, const char **out_path) {

    for (int i = 1; i < argc; i++) {
        if (strcmp(argv[i], "-o") == 0) {
            if (i + 1 >= argc) fatal("-o needs a path");
            *out_path = argv[++i];
        } else if (strcmp(argv[i], "-I") == 0) {
            if (i + 1 >= argc) fatal("-I needs a path");
            add_search_root(argv[++i]);
        } else if (strcmp(argv[i], "--lib") == 0) {
            library_mode = 1;
        } else if (strcmp(argv[i], "-release") == 0) {
            release_mode = 1;
        } else {
            if (*in_path) fatal("multiple input files given ('%s' and '%s')", *in_path, argv[i]);
            *in_path = argv[i];
        }
    }
    if (!*in_path) fatal("usage: klinc <file> [-I root] -o <out.s>");
}

// ---- CLI:  klinc <file> [-I root] -o <out.s> -------------------------------
int main(int argc, char **argv) {
    const char *in_path = NULL;
    const char *out_path = NULL;

    // One arena for everything with compilation lifetime: source, names, nodes.
    Arena *arena = arena_new(0);
    ast_arena = arena;
    parse_options(argc, argv, &in_path, &out_path);
    load_project(in_path);
    pos = 0;
    Node *program = parse_program();   // syntax/name errors exit via error_at

    // Generate into memory first; only touch the output file on full success.
    char  *asm_buf  = NULL;
    size_t asm_size = 0;
    FILE  *mem = open_memstream(&asm_buf, &asm_size);
    if (!mem) { arena_free(arena); fatal("out of memory"); }

    codegen(mem, program);

    if (fclose(mem) != 0) { free(asm_buf); arena_free(arena); fatal("codegen buffer error"); }

    // NOTE: asm_buf is malloc'd inside glibc by open_memstream, not by our
    // arena, so it must be free'd with free() and cannot be arena-allocated.
    // This is the one sanctioned free() in the compiler; rule 5 stays general.
    FILE *out = stdout;
    if (out_path) {
        out = fopen(out_path, "w");
        if (!out) { free(asm_buf); arena_free(arena); fatal("cannot write %s", out_path); }
    }

    int failed = fwrite(asm_buf, 1, asm_size, out) != asm_size || fflush(out) != 0 || ferror(out);
    // A filesystem may report the last write error only at close.
    if (out_path && fclose(out) != 0) failed = 1;
    free(asm_buf);        // libc-owned, see NOTE above
    arena_free(arena);    // the one arena, released once
    if (failed) fatal("error writing output");
    return 0;
}
