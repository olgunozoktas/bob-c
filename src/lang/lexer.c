#include "lang/lang.h"

static bool is_alpha_c(char c) {
    return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}

static bool is_digit_c(char c) {
    return (c >= '0' && c <= '9');
}

static bool is_alnum_c(char c) {
    return is_alpha_c(c) || is_digit_c(c);
}

static bool tok_push(bobc_ctx_t *ctx, bobc_tok_list_t *out, bobc_tok_t t) {
    if (out->count == out->cap) {
        uint32_t ncap = out->cap ? out->cap * 2u : 128u;
        bobc_tok_t *nt = (bobc_tok_t *)bobc_realloc(
            ctx, out->toks, (size_t)out->cap * sizeof(bobc_tok_t), (size_t)ncap * sizeof(bobc_tok_t));
        if (!nt) return false;
        out->toks = nt;
        out->cap = ncap;
    }
    out->toks[out->count++] = t;
    return true;
}

void bobc_tok_list_free(bobc_ctx_t *ctx, bobc_tok_list_t *list) {
    if (!list) return;
    if (list->toks) bobc_free(ctx, list->toks, (size_t)list->cap * sizeof(bobc_tok_t));
    list->toks = NULL;
    list->count = 0;
    list->cap = 0;
}

bobc_status_t bobc_lex(bobc_ctx_t *ctx, const char *src, size_t len, bobc_tok_list_t *out, bobc_doc_t *doc) {
    memset(out, 0, sizeof(*out));
    size_t i = 0;
    uint32_t line = 1, col = 1;
    int bracket_depth = 0;

    while (i < len) {
        char c = src[i];
        if (c == ' ' || c == '\t' || c == '\r') {
            i++; col++;
            continue;
        }
        if (c == '#') {
            while (i < len && src[i] != '\n') { i++; col++; }
            continue;
        }
        if (c == '\\' && i + 1 < len && (src[i + 1] == '\n' || (src[i + 1] == '\r' && i + 2 < len && src[i + 2] == '\n'))) {
            i++;
            if (src[i] == '\r') i++;
            i++;
            line++; col = 1;
            continue;
        }
        if (c == '\n') {
            uint32_t tl = line, tc = col;
            i++; line++; col = 1;
            /* Peek ahead: skip blank lines/comments; if next non-space token is '|', treat as line continuation! */
            if (bracket_depth == 0) {
                size_t j = i;
                while (j < len) {
                    if (src[j] == ' ' || src[j] == '\t' || src[j] == '\r') { j++; continue; }
                    if (src[j] == '#') { while (j < len && src[j] != '\n') j++; continue; }
                    if (src[j] == '\n') { j++; continue; }
                    break;
                }
                if (j < len && src[j] == '|') {
                    continue;
                }
                if (out->count > 0 && out->toks[out->count - 1].kind != TOK_NL &&
                    out->toks[out->count - 1].kind != TOK_SEMI &&
                    out->toks[out->count - 1].kind != TOK_PIPE) {
                    bobc_tok_t t = { TOK_NL, src + i - 1, 1, tl, tc, 0.0 };
                    if (!tok_push(ctx, out, t)) return BOBC_ERR_OOM;
                }
            }
            continue;
        }

        uint32_t tl = line, tc = col;

        /* String literal */
        if (c == '"' || c == '\'') {
            char quote = c;
            size_t start = i + 1;
            i++; col++;
            while (i < len && src[i] != quote) {
                if (src[i] == '\\' && i + 1 < len) { i += 2; col += 2; continue; }
                if (src[i] == '\n') {
                    if (doc) bobc_doc_push_diag(doc, BOBC_ERR_SYNTAX, tl, tc, false, "unterminated string literal", "close the string with a matching quote");
                    bobc_tok_list_free(ctx, out);
                    return BOBC_ERR_SYNTAX;
                }
                i++; col++;
            }
            if (i >= len) {
                if (doc) bobc_doc_push_diag(doc, BOBC_ERR_SYNTAX, tl, tc, false, "unterminated string literal", "close the string with a matching quote");
                bobc_tok_list_free(ctx, out);
                return BOBC_ERR_SYNTAX;
            }
            bobc_tok_t t = { TOK_STR, src + start, (uint32_t)(i - start), tl, tc, 0.0 };
            if (!tok_push(ctx, out, t)) return BOBC_ERR_OOM;
            i++; col++;
            continue;
        }

        /* Number literal */
        if (is_digit_c(c) || (c == '.' && i + 1 < len && is_digit_c(src[i + 1]))) {
            size_t start = i;
            while (i < len && is_digit_c(src[i])) { i++; col++; }
            if (i < len && src[i] == '.') {
                i++; col++;
                while (i < len && is_digit_c(src[i])) { i++; col++; }
            }
            if (i < len && (src[i] == 'e' || src[i] == 'E')) {
                i++; col++;
                if (i < len && (src[i] == '+' || src[i] == '-')) { i++; col++; }
                while (i < len && is_digit_c(src[i])) { i++; col++; }
            }
            char numbuf[128];
            size_t nlen = i - start;
            if (nlen >= sizeof(numbuf)) nlen = sizeof(numbuf) - 1;
            memcpy(numbuf, src + start, nlen);
            numbuf[nlen] = '\0';
            double val = strtod(numbuf, NULL);
            bobc_tok_t t = { TOK_NUM, src + start, (uint32_t)(i - start), tl, tc, val };
            if (!tok_push(ctx, out, t)) return BOBC_ERR_OOM;
            continue;
        }

        /* Identifier or keyword */
        if (is_alpha_c(c)) {
            size_t start = i;
            while (i < len && is_alnum_c(src[i])) { i++; col++; }
            uint32_t ilen = (uint32_t)(i - start);
            bobc_tok_kind_t k = TOK_IDENT;
            if (ilen == 3 && memcmp(src + start, "def", 3) == 0) k = TOK_KW_DEF;
            else if (ilen == 3 && memcmp(src + start, "for", 3) == 0) k = TOK_KW_FOR;
            else if (ilen == 2 && memcmp(src + start, "in", 2) == 0) k = TOK_KW_IN;
            else if (ilen == 2 && memcmp(src + start, "if", 2) == 0) k = TOK_KW_IF;
            else if (ilen == 4 && memcmp(src + start, "else", 4) == 0) k = TOK_KW_ELSE;
            else if (ilen == 3 && memcmp(src + start, "and", 3) == 0) k = TOK_KW_AND;
            else if (ilen == 2 && memcmp(src + start, "or", 2) == 0) k = TOK_KW_OR;
            else if (ilen == 3 && memcmp(src + start, "not", 3) == 0) k = TOK_KW_NOT;
            else if (ilen == 4 && (memcmp(src + start, "true", 4) == 0 || memcmp(src + start, "True", 4) == 0)) k = TOK_KW_TRUE;
            else if (ilen == 5 && (memcmp(src + start, "false", 5) == 0 || memcmp(src + start, "False", 5) == 0)) k = TOK_KW_FALSE;
            else if (ilen == 6 && memcmp(src + start, "assert", 6) == 0) k = TOK_KW_ASSERT;

            bobc_tok_t t = { k, src + start, ilen, tl, tc, 0.0 };
            if (!tok_push(ctx, out, t)) return BOBC_ERR_OOM;
            continue;
        }

        /* Two-character operators */
        char next = (i + 1 < len) ? src[i + 1] : '\0';
        bobc_tok_kind_t k = TOK_EOF;
        uint32_t adv = 1;
        if (c == '=' && next == '=') { k = TOK_EQEQ; adv = 2; }
        else if (c == '!' && next == '=') { k = TOK_NEQ; adv = 2; }
        else if (c == '<' && next == '=') { k = TOK_LE; adv = 2; }
        else if (c == '>' && next == '=') { k = TOK_GE; adv = 2; }
        else if (c == '/' && next == '/') { k = TOK_DSLASH; adv = 2; }
        else if (c == '*' && next == '*') { k = TOK_DSTAR; adv = 2; }
        else {
            switch (c) {
                case '(': k = TOK_LPAREN; bracket_depth++; break;
                case ')': k = TOK_RPAREN; if (bracket_depth > 0) bracket_depth--; break;
                case '[': k = TOK_LBRACK; bracket_depth++; break;
                case ']': k = TOK_RBRACK; if (bracket_depth > 0) bracket_depth--; break;
                case ',': k = TOK_COMMA; break;
                case ':': k = TOK_COLON; break;
                case ';': k = TOK_SEMI; break;
                case '|': k = TOK_PIPE; break;
                case '=': k = TOK_EQ; break;
                case '<': k = TOK_LT; break;
                case '>': k = TOK_GT; break;
                case '+': k = TOK_PLUS; break;
                case '-': k = TOK_MINUS; break;
                case '*': k = TOK_STAR; break;
                case '/': k = TOK_SLASH; break;
                case '%': k = TOK_PERCENT; break;
                default: break;
            }
        }
        if (k == TOK_EOF) {
            char msg[128];
            snprintf(msg, sizeof(msg), "unexpected character '%c' (0x%02x)", (c >= 32 && c < 127) ? c : '?', (unsigned char)c);
            if (doc) bobc_doc_push_diag(doc, BOBC_ERR_SYNTAX, tl, tc, false, msg, "check .pipe syntax");
            bobc_tok_list_free(ctx, out);
            return BOBC_ERR_SYNTAX;
        }
        bobc_tok_t t = { k, src + i, adv, tl, tc, 0.0 };
        if (!tok_push(ctx, out, t)) return BOBC_ERR_OOM;
        i += adv; col += adv;
    }

    bobc_tok_t eof = { TOK_EOF, src + len, 0, line, col, 0.0 };
    if (!tok_push(ctx, out, eof)) return BOBC_ERR_OOM;
    return BOBC_OK;
}
