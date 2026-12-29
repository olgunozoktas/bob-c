#include "lang/lang.h"

typedef struct {
    bobc_ctx_t *ctx;
    const bobc_tok_t *toks;
    uint32_t count;
    uint32_t pos;
    bobc_doc_t *doc;
    uint32_t depth;
} parser_t;

static const bobc_tok_t *peek(const parser_t *p) {
    return &p->toks[p->pos < p->count ? p->pos : p->count - 1u];
}

static const bobc_tok_t *peek_at(const parser_t *p, uint32_t off) {
    uint32_t idx = p->pos + off;
    return &p->toks[idx < p->count ? idx : p->count - 1u];
}

static const bobc_tok_t *advance(parser_t *p) {
    const bobc_tok_t *t = peek(p);
    if (p->pos + 1u < p->count) p->pos++;
    return t;
}

static bool match(parser_t *p, bobc_tok_kind_t k) {
    if (peek(p)->kind == k) { advance(p); return true; }
    return false;
}

static char *tok_copy_str(bobc_ctx_t *ctx, const bobc_tok_t *t) {
    char *s = (char *)bobc_alloc(ctx, (size_t)t->len + 1u);
    if (!s) return NULL;
    if (t->len > 0) memcpy(s, t->start, t->len);
    s[t->len] = '\0';
    return s;
}

static bobc_ast_t *ast_new(bobc_ctx_t *ctx, bobc_ast_kind_t k, const bobc_tok_t *t) {
    bobc_ast_t *n = (bobc_ast_t *)bobc_calloc(ctx, 1, sizeof(bobc_ast_t));
    if (!n) return NULL;
    n->kind = k;
    if (t) { n->line = t->line; n->col = t->col; }
    return n;
}

void bobc_ast_free(bobc_ctx_t *ctx, bobc_ast_t *n) {
    if (!n) return;
    switch (n->kind) {
        case AST_STR:
        case AST_IDENT:
            if (n->u.str) bobc_free(ctx, n->u.str, strlen(n->u.str) + 1);
            break;
        case AST_UNARY:
            bobc_ast_free(ctx, n->u.unary.operand);
            break;
        case AST_BINOP:
            bobc_ast_free(ctx, n->u.bin.left);
            bobc_ast_free(ctx, n->u.bin.right);
            break;
        case AST_TERNARY:
            bobc_ast_free(ctx, n->u.ternary.then_e);
            bobc_ast_free(ctx, n->u.ternary.cond);
            bobc_ast_free(ctx, n->u.ternary.else_e);
            break;
        case AST_PIPE:
            bobc_ast_free(ctx, n->u.pipe.left);
            bobc_ast_free(ctx, n->u.pipe.right);
            break;
        case AST_CALL:
            if (n->u.call.name) bobc_free(ctx, n->u.call.name, strlen(n->u.call.name) + 1);
            for (uint32_t i = 0; i < n->u.call.arg_count; ++i) {
                if (n->u.call.args[i].name) bobc_free(ctx, n->u.call.args[i].name, strlen(n->u.call.args[i].name) + 1);
                bobc_ast_free(ctx, n->u.call.args[i].val);
            }
            if (n->u.call.args) bobc_free(ctx, n->u.call.args, n->u.call.arg_count * sizeof(bobc_arg_t));
            break;
        case AST_LIST:
        case AST_TUPLE:
            for (uint32_t i = 0; i < n->u.list.count; ++i) bobc_ast_free(ctx, n->u.list.items[i]);
            if (n->u.list.items) bobc_free(ctx, n->u.list.items, n->u.list.count * sizeof(bobc_ast_t *));
            break;
        case AST_COMP:
            bobc_ast_free(ctx, n->u.comp.elem);
            for (uint32_t i = 0; i < n->u.comp.clause_count; ++i) {
                for (uint32_t j = 0; j < n->u.comp.clauses[i].var_count; ++j) {
                    if (n->u.comp.clauses[i].var_names[j])
                        bobc_free(ctx, n->u.comp.clauses[i].var_names[j], strlen(n->u.comp.clauses[i].var_names[j]) + 1);
                }
                if (n->u.comp.clauses[i].var_names)
                    bobc_free(ctx, n->u.comp.clauses[i].var_names, n->u.comp.clauses[i].var_count * sizeof(char *));
                bobc_ast_free(ctx, n->u.comp.clauses[i].iter);
            }
            if (n->u.comp.clauses) bobc_free(ctx, n->u.comp.clauses, n->u.comp.clause_count * sizeof(bobc_comp_clause_t));
            bobc_ast_free(ctx, n->u.comp.cond);
            break;
        case AST_INDEX:
        case AST_SLICE:
            bobc_ast_free(ctx, n->u.index.obj);
            bobc_ast_free(ctx, n->u.index.idx);
            bobc_ast_free(ctx, n->u.index.end_idx);
            break;
        case AST_STMT_ASSIGN:
            if (n->u.assign.name) bobc_free(ctx, n->u.assign.name, strlen(n->u.assign.name) + 1);
            bobc_ast_free(ctx, n->u.assign.expr);
            break;
        case AST_STMT_DEF:
            if (n->u.def.name) bobc_free(ctx, n->u.def.name, strlen(n->u.def.name) + 1);
            for (uint32_t i = 0; i < n->u.def.param_count; ++i) {
                if (n->u.def.params[i]) bobc_free(ctx, n->u.def.params[i], strlen(n->u.def.params[i]) + 1);
                bobc_ast_free(ctx, n->u.def.defaults[i]);
            }
            if (n->u.def.params) bobc_free(ctx, n->u.def.params, n->u.def.param_count * sizeof(char *));
            if (n->u.def.defaults) bobc_free(ctx, n->u.def.defaults, n->u.def.param_count * sizeof(bobc_ast_t *));
            bobc_ast_free(ctx, n->u.def.body);
            break;
        case AST_STMT_ASSERT:
            bobc_ast_free(ctx, n->u.assert_s.cond);
            bobc_ast_free(ctx, n->u.assert_s.msg);
            break;
        case AST_STMT_EXPR:
            bobc_ast_free(ctx, n->u.expr_s.expr);
            break;
        default: break;
    }
    bobc_free(ctx, n, sizeof(bobc_ast_t));
}

void bobc_program_free(bobc_ctx_t *ctx, bobc_program_t *prog) {
    if (!prog) return;
    for (uint32_t i = 0; i < prog->count; ++i) bobc_ast_free(ctx, prog->stmts[i]);
    if (prog->stmts) bobc_free(ctx, prog->stmts, prog->count * sizeof(bobc_ast_t *));
    prog->stmts = NULL;
    prog->count = 0;
}

static bobc_ast_t *parse_expr(parser_t *p);
static bobc_ast_t *parse_pipe(parser_t *p);

static bobc_ast_t *parse_primary(parser_t *p) {
    if (++p->depth > 128u) {
        if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_BUDGET, peek(p)->line, peek(p)->col, false, "expression nesting depth exceeded", "simplify nested expressions");
        return NULL;
    }
    const bobc_tok_t *t = peek(p);
    bobc_ast_t *res = NULL;

    if (t->kind == TOK_NUM) {
        advance(p);
        res = ast_new(p->ctx, AST_NUM, t);
        if (res) res->u.num = t->num_val;
    } else if (t->kind == TOK_KW_TRUE || t->kind == TOK_KW_FALSE) {
        advance(p);
        res = ast_new(p->ctx, AST_BOOL, t);
        if (res) res->u.bval = (t->kind == TOK_KW_TRUE);
    } else if (t->kind == TOK_STR) {
        advance(p);
        res = ast_new(p->ctx, AST_STR, t);
        if (res) res->u.str = tok_copy_str(p->ctx, t);
    } else if (t->kind == TOK_IDENT) {
        advance(p);
        if (peek(p)->kind == TOK_LPAREN) {
            advance(p); /* '(' */
            res = ast_new(p->ctx, AST_CALL, t);
            if (!res) { p->depth--; return NULL; }
            res->u.call.name = tok_copy_str(p->ctx, t);
            bobc_arg_t *args = NULL;
            uint32_t ac = 0;
            while (peek(p)->kind != TOK_RPAREN && peek(p)->kind != TOK_EOF) {
                char *kw = NULL;
                if (peek(p)->kind == TOK_IDENT && peek_at(p, 1)->kind == TOK_EQ) {
                    const bobc_tok_t *kt = advance(p);
                    advance(p); /* '=' */
                    kw = tok_copy_str(p->ctx, kt);
                }
                bobc_ast_t *val = parse_expr(p);
                if (!val) {
                    if (kw) bobc_free(p->ctx, kw, strlen(kw) + 1);
                    res->u.call.args = args; res->u.call.arg_count = ac;
                    bobc_ast_free(p->ctx, res);
                    p->depth--;
                    return NULL;
                }
                bobc_arg_t *na = (bobc_arg_t *)bobc_realloc(p->ctx, args, ac * sizeof(bobc_arg_t), (ac + 1) * sizeof(bobc_arg_t));
                if (!na) {
                    if (kw) bobc_free(p->ctx, kw, strlen(kw) + 1);
                    bobc_ast_free(p->ctx, val);
                    res->u.call.args = args; res->u.call.arg_count = ac;
                    bobc_ast_free(p->ctx, res);
                    p->depth--;
                    return NULL;
                }
                args = na;
                args[ac].name = kw;
                args[ac].val = val;
                ac++;
                if (!match(p, TOK_COMMA)) break;
            }
            res->u.call.args = args;
            res->u.call.arg_count = ac;
            if (!match(p, TOK_RPAREN)) {
                if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected ')' after call arguments", "add closing ')'");
                bobc_ast_free(p->ctx, res);
                p->depth--;
                return NULL;
            }
        } else {
            res = ast_new(p->ctx, AST_IDENT, t);
            if (res) res->u.str = tok_copy_str(p->ctx, t);
        }
    } else if (t->kind == TOK_LPAREN) {
        advance(p);
        if (match(p, TOK_RPAREN)) {
            res = ast_new(p->ctx, AST_TUPLE, t);
        } else {
            bobc_ast_t *first = parse_expr(p);
            if (!first) { p->depth--; return NULL; }
            if (match(p, TOK_COMMA)) {
                res = ast_new(p->ctx, AST_TUPLE, t);
                bobc_ast_t **items = (bobc_ast_t **)bobc_alloc(p->ctx, sizeof(bobc_ast_t *));
                items[0] = first;
                uint32_t cnt = 1;
                while (peek(p)->kind != TOK_RPAREN && peek(p)->kind != TOK_EOF) {
                    bobc_ast_t *it = parse_expr(p);
                    if (!it) {
                        res->u.list.items = items; res->u.list.count = cnt;
                        bobc_ast_free(p->ctx, res);
                        p->depth--;
                        return NULL;
                    }
                    bobc_ast_t **ni = (bobc_ast_t **)bobc_realloc(p->ctx, items, cnt * sizeof(bobc_ast_t *), (cnt + 1) * sizeof(bobc_ast_t *));
                    if (!ni) { bobc_ast_free(p->ctx, it); break; }
                    items = ni; items[cnt++] = it;
                    if (!match(p, TOK_COMMA)) break;
                }
                res->u.list.items = items;
                res->u.list.count = cnt;
            } else {
                res = first;
            }
            if (!match(p, TOK_RPAREN)) {
                if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected ')'", "close parenthesis");
                bobc_ast_free(p->ctx, res);
                p->depth--;
                return NULL;
            }
        }
    } else if (t->kind == TOK_LBRACK) {
        advance(p);
        if (match(p, TOK_RBRACK)) {
            res = ast_new(p->ctx, AST_LIST, t);
        } else {
            bobc_ast_t *first = parse_expr(p);
            if (!first) { p->depth--; return NULL; }
            if (peek(p)->kind == TOK_KW_FOR) {
                /* List comprehension: [elem for x in iter (for y in iter2)* (if cond)?] */
                res = ast_new(p->ctx, AST_COMP, t);
                res->u.comp.elem = first;
                bobc_comp_clause_t *clauses = NULL;
                uint32_t cc = 0;
                while (match(p, TOK_KW_FOR)) {
                    bool wrapped = match(p, TOK_LPAREN);
                    char **vnames = NULL;
                    uint32_t vcnt = 0;
                    for (;;) {
                        const bobc_tok_t *vt = peek(p);
                        if (vt->kind != TOK_IDENT) {
                            if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, vt->line, vt->col, false, "expected loop variable name after 'for'", NULL);
                            for (uint32_t k = 0; k < vcnt; ++k) bobc_free(p->ctx, vnames[k], strlen(vnames[k]) + 1);
                            if (vnames) bobc_free(p->ctx, vnames, vcnt * sizeof(char *));
                            res->u.comp.clauses = clauses; res->u.comp.clause_count = cc;
                            bobc_ast_free(p->ctx, res); p->depth--; return NULL;
                        }
                        advance(p);
                        char *vn = tok_copy_str(p->ctx, vt);
                        char **nv = (char **)bobc_realloc(p->ctx, vnames, vcnt * sizeof(char *), (vcnt + 1) * sizeof(char *));
                        if (!vn || !nv) {
                            if (vn) bobc_free(p->ctx, vn, strlen(vn) + 1);
                            for (uint32_t k = 0; k < vcnt; ++k) bobc_free(p->ctx, vnames[k], strlen(vnames[k]) + 1);
                            if (vnames) bobc_free(p->ctx, vnames, vcnt * sizeof(char *));
                            res->u.comp.clauses = clauses; res->u.comp.clause_count = cc;
                            bobc_ast_free(p->ctx, res); p->depth--; return NULL;
                        }
                        vnames = nv;
                        vnames[vcnt++] = vn;
                        if (!match(p, TOK_COMMA)) break;
                    }
                    if (wrapped && !match(p, TOK_RPAREN)) {
                        if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected ')' after tuple loop variables", NULL);
                        for (uint32_t k = 0; k < vcnt; ++k) bobc_free(p->ctx, vnames[k], strlen(vnames[k]) + 1);
                        if (vnames) bobc_free(p->ctx, vnames, vcnt * sizeof(char *));
                        res->u.comp.clauses = clauses; res->u.comp.clause_count = cc;
                        bobc_ast_free(p->ctx, res); p->depth--; return NULL;
                    }
                    if (!match(p, TOK_KW_IN)) {
                        if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected 'in' in comprehension", NULL);
                        for (uint32_t k = 0; k < vcnt; ++k) bobc_free(p->ctx, vnames[k], strlen(vnames[k]) + 1);
                        if (vnames) bobc_free(p->ctx, vnames, vcnt * sizeof(char *));
                        res->u.comp.clauses = clauses; res->u.comp.clause_count = cc;
                        bobc_ast_free(p->ctx, res); p->depth--; return NULL;
                    }
                    bobc_ast_t *it = parse_pipe(p);
                    if (!it) {
                        for (uint32_t k = 0; k < vcnt; ++k) bobc_free(p->ctx, vnames[k], strlen(vnames[k]) + 1);
                        if (vnames) bobc_free(p->ctx, vnames, vcnt * sizeof(char *));
                        res->u.comp.clauses = clauses; res->u.comp.clause_count = cc;
                        bobc_ast_free(p->ctx, res); p->depth--; return NULL;
                    }
                    bobc_comp_clause_t *nc = (bobc_comp_clause_t *)bobc_realloc(
                        p->ctx, clauses, cc * sizeof(bobc_comp_clause_t), (cc + 1) * sizeof(bobc_comp_clause_t));
                    if (!nc) {
                        for (uint32_t k = 0; k < vcnt; ++k) bobc_free(p->ctx, vnames[k], strlen(vnames[k]) + 1);
                        if (vnames) bobc_free(p->ctx, vnames, vcnt * sizeof(char *));
                        bobc_ast_free(p->ctx, it); break;
                    }
                    clauses = nc;
                    clauses[cc].var_names = vnames;
                    clauses[cc].var_count = vcnt;
                    clauses[cc].iter = it;
                    cc++;
                }
                res->u.comp.clauses = clauses;
                res->u.comp.clause_count = cc;
                if (match(p, TOK_KW_IF)) {
                    res->u.comp.cond = parse_expr(p);
                }
                if (!match(p, TOK_RBRACK)) {
                    if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected ']' after list comprehension", NULL);
                    bobc_ast_free(p->ctx, res); p->depth--; return NULL;
                }
            } else {
                res = ast_new(p->ctx, AST_LIST, t);
                bobc_ast_t **items = (bobc_ast_t **)bobc_alloc(p->ctx, sizeof(bobc_ast_t *));
                items[0] = first;
                uint32_t cnt = 1;
                while (match(p, TOK_COMMA)) {
                    if (peek(p)->kind == TOK_RBRACK) break;
                    bobc_ast_t *it = parse_expr(p);
                    if (!it) {
                        res->u.list.items = items; res->u.list.count = cnt;
                        bobc_ast_free(p->ctx, res); p->depth--; return NULL;
                    }
                    bobc_ast_t **ni = (bobc_ast_t **)bobc_realloc(p->ctx, items, cnt * sizeof(bobc_ast_t *), (cnt + 1) * sizeof(bobc_ast_t *));
                    if (!ni) { bobc_ast_free(p->ctx, it); break; }
                    items = ni; items[cnt++] = it;
                }
                res->u.list.items = items;
                res->u.list.count = cnt;
                if (!match(p, TOK_RBRACK)) {
                    if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected ']'", NULL);
                    bobc_ast_free(p->ctx, res); p->depth--; return NULL;
                }
            }
        }
    } else {
        if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, t->line, t->col, false, "unexpected token in expression", "expected a number, identifier, call, or list");
        p->depth--;
        return NULL;
    }

    /* Postfix indexing / slicing: expr[i] or expr[a:b] */
    while (res && peek(p)->kind == TOK_LBRACK) {
        const bobc_tok_t *lt = advance(p);
        bobc_ast_t *start = NULL, *end = NULL;
        bool is_slice = false, has_start = false, has_end = false;
        if (peek(p)->kind != TOK_COLON) {
            start = parse_expr(p);
            if (!start) { bobc_ast_free(p->ctx, res); p->depth--; return NULL; }
            has_start = true;
        }
        if (match(p, TOK_COLON)) {
            is_slice = true;
            if (peek(p)->kind != TOK_RBRACK) {
                end = parse_expr(p);
                if (!end) { bobc_ast_free(p->ctx, start); bobc_ast_free(p->ctx, res); p->depth--; return NULL; }
                has_end = true;
            }
        }
        if (!match(p, TOK_RBRACK)) {
            if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected ']' in subscript", NULL);
            bobc_ast_free(p->ctx, start); bobc_ast_free(p->ctx, end); bobc_ast_free(p->ctx, res);
            p->depth--; return NULL;
        }
        bobc_ast_t *idxn = ast_new(p->ctx, is_slice ? AST_SLICE : AST_INDEX, lt);
        if (!idxn) { bobc_ast_free(p->ctx, start); bobc_ast_free(p->ctx, end); bobc_ast_free(p->ctx, res); p->depth--; return NULL; }
        idxn->u.index.obj = res;
        idxn->u.index.idx = start;
        idxn->u.index.end_idx = end;
        idxn->u.index.has_start = has_start;
        idxn->u.index.has_end = has_end;
        res = idxn;
    }

    p->depth--;
    return res;
}

static bobc_ast_t *parse_unary(parser_t *p);

static bobc_ast_t *parse_power(parser_t *p) {
    bobc_ast_t *left = parse_primary(p);
    if (!left) return NULL;
    if (peek(p)->kind == TOK_DSTAR) {
        const bobc_tok_t *op = advance(p);
        bobc_ast_t *right = parse_unary(p);
        if (!right) { bobc_ast_free(p->ctx, left); return NULL; }
        bobc_ast_t *n = ast_new(p->ctx, AST_BINOP, op);
        if (!n) { bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, right); return NULL; }
        n->u.bin.op = TOK_DSTAR; n->u.bin.left = left; n->u.bin.right = right;
        return n;
    }
    return left;
}

static bobc_ast_t *parse_unary(parser_t *p) {
    if (peek(p)->kind == TOK_MINUS || peek(p)->kind == TOK_PLUS) {
        const bobc_tok_t *op = advance(p);
        bobc_ast_t *e = parse_unary(p);
        if (!e) return NULL;
        bobc_ast_t *n = ast_new(p->ctx, AST_UNARY, op);
        if (!n) { bobc_ast_free(p->ctx, e); return NULL; }
        n->u.unary.op = op->kind; n->u.unary.operand = e;
        return n;
    }
    return parse_power(p);
}

static bobc_ast_t *parse_mul(parser_t *p) {
    bobc_ast_t *left = parse_unary(p);
    while (left && (peek(p)->kind == TOK_STAR || peek(p)->kind == TOK_SLASH ||
                    peek(p)->kind == TOK_DSLASH || peek(p)->kind == TOK_PERCENT)) {
        const bobc_tok_t *op = advance(p);
        bobc_ast_t *right = parse_unary(p);
        if (!right) { bobc_ast_free(p->ctx, left); return NULL; }
        bobc_ast_t *n = ast_new(p->ctx, AST_BINOP, op);
        if (!n) { bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, right); return NULL; }
        n->u.bin.op = op->kind; n->u.bin.left = left; n->u.bin.right = right;
        left = n;
    }
    return left;
}

static bobc_ast_t *parse_add(parser_t *p) {
    bobc_ast_t *left = parse_mul(p);
    while (left && (peek(p)->kind == TOK_PLUS || peek(p)->kind == TOK_MINUS)) {
        const bobc_tok_t *op = advance(p);
        bobc_ast_t *right = parse_mul(p);
        if (!right) { bobc_ast_free(p->ctx, left); return NULL; }
        bobc_ast_t *n = ast_new(p->ctx, AST_BINOP, op);
        if (!n) { bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, right); return NULL; }
        n->u.bin.op = op->kind; n->u.bin.left = left; n->u.bin.right = right;
        left = n;
    }
    return left;
}

static bobc_ast_t *parse_cmp(parser_t *p) {
    bobc_ast_t *left = parse_add(p);
    while (left && (peek(p)->kind == TOK_EQEQ || peek(p)->kind == TOK_NEQ ||
                    peek(p)->kind == TOK_LT || peek(p)->kind == TOK_LE ||
                    peek(p)->kind == TOK_GT || peek(p)->kind == TOK_GE)) {
        const bobc_tok_t *op = advance(p);
        bobc_ast_t *right = parse_add(p);
        if (!right) { bobc_ast_free(p->ctx, left); return NULL; }
        bobc_ast_t *n = ast_new(p->ctx, AST_BINOP, op);
        if (!n) { bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, right); return NULL; }
        n->u.bin.op = op->kind; n->u.bin.left = left; n->u.bin.right = right;
        left = n;
    }
    return left;
}

static bobc_ast_t *parse_not(parser_t *p) {
    if (peek(p)->kind == TOK_KW_NOT) {
        const bobc_tok_t *op = advance(p);
        bobc_ast_t *e = parse_not(p);
        if (!e) return NULL;
        bobc_ast_t *n = ast_new(p->ctx, AST_UNARY, op);
        if (!n) { bobc_ast_free(p->ctx, e); return NULL; }
        n->u.unary.op = TOK_KW_NOT; n->u.unary.operand = e;
        return n;
    }
    return parse_cmp(p);
}

static bobc_ast_t *parse_and(parser_t *p) {
    bobc_ast_t *left = parse_not(p);
    while (left && peek(p)->kind == TOK_KW_AND) {
        const bobc_tok_t *op = advance(p);
        bobc_ast_t *right = parse_not(p);
        if (!right) { bobc_ast_free(p->ctx, left); return NULL; }
        bobc_ast_t *n = ast_new(p->ctx, AST_BINOP, op);
        if (!n) { bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, right); return NULL; }
        n->u.bin.op = TOK_KW_AND; n->u.bin.left = left; n->u.bin.right = right;
        left = n;
    }
    return left;
}

static bobc_ast_t *parse_or(parser_t *p) {
    bobc_ast_t *left = parse_and(p);
    while (left && peek(p)->kind == TOK_KW_OR) {
        const bobc_tok_t *op = advance(p);
        bobc_ast_t *right = parse_and(p);
        if (!right) { bobc_ast_free(p->ctx, left); return NULL; }
        bobc_ast_t *n = ast_new(p->ctx, AST_BINOP, op);
        if (!n) { bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, right); return NULL; }
        n->u.bin.op = TOK_KW_OR; n->u.bin.left = left; n->u.bin.right = right;
        left = n;
    }
    return left;
}

static bobc_ast_t *parse_pipe(parser_t *p) {
    bobc_ast_t *left = parse_or(p);
    while (left && peek(p)->kind == TOK_PIPE) {
        const bobc_tok_t *op = advance(p);
        bobc_ast_t *right = parse_or(p);
        if (!right) { bobc_ast_free(p->ctx, left); return NULL; }
        bobc_ast_t *n = ast_new(p->ctx, AST_PIPE, op);
        if (!n) { bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, right); return NULL; }
        n->u.pipe.left = left; n->u.pipe.right = right;
        left = n;
    }
    return left;
}

static bobc_ast_t *parse_expr(parser_t *p) {
    bobc_ast_t *left = parse_pipe(p);
    if (!left) return NULL;
    if (peek(p)->kind == TOK_KW_IF) {
        const bobc_tok_t *ift = advance(p);
        bobc_ast_t *cond = parse_or(p);
        if (!cond || !match(p, TOK_KW_ELSE)) {
            if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected 'else' in conditional expression", "use: a if cond else b");
            bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, cond);
            return NULL;
        }
        bobc_ast_t *else_e = parse_expr(p);
        if (!else_e) { bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, cond); return NULL; }
        bobc_ast_t *n = ast_new(p->ctx, AST_TERNARY, ift);
        if (!n) { bobc_ast_free(p->ctx, left); bobc_ast_free(p->ctx, cond); bobc_ast_free(p->ctx, else_e); return NULL; }
        n->u.ternary.then_e = left; n->u.ternary.cond = cond; n->u.ternary.else_e = else_e;
        return n;
    }
    return left;
}

static bobc_ast_t *parse_stmt(parser_t *p) {
    const bobc_tok_t *t = peek(p);
    if (t->kind == TOK_KW_DEF) {
        advance(p);
        const bobc_tok_t *nt = peek(p);
        if (nt->kind != TOK_IDENT) {
            if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, nt->line, nt->col, false, "expected function name after 'def'", NULL);
            return NULL;
        }
        advance(p);
        if (!match(p, TOK_LPAREN)) {
            if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected '(' after function name", NULL);
            return NULL;
        }
        char **params = NULL;
        bobc_ast_t **defs = NULL;
        uint32_t pc = 0;
        while (peek(p)->kind != TOK_RPAREN && peek(p)->kind != TOK_EOF) {
            const bobc_tok_t *pt = peek(p);
            if (pt->kind != TOK_IDENT) break;
            advance(p);
            bobc_ast_t *dv = NULL;
            if (match(p, TOK_EQ)) dv = parse_expr(p);
            char **np = (char **)bobc_realloc(p->ctx, params, pc * sizeof(char *), (pc + 1) * sizeof(char *));
            bobc_ast_t **nd = np ? (bobc_ast_t **)bobc_realloc(p->ctx, defs, pc * sizeof(bobc_ast_t *), (pc + 1) * sizeof(bobc_ast_t *)) : NULL;
            if (!np || !nd) {
                if (np) params = np;
                if (nd) defs = nd;
                bobc_ast_free(p->ctx, dv);
                goto def_fail;
            }
            params = np; defs = nd;
            params[pc] = tok_copy_str(p->ctx, pt);
            defs[pc] = dv;
            pc++;
            if (!match(p, TOK_COMMA)) break;
        }
        if (!match(p, TOK_RPAREN) || !match(p, TOK_EQ)) {
            if (p->doc) bobc_doc_push_diag(p->doc, BOBC_ERR_SYNTAX, peek(p)->line, peek(p)->col, false, "expected ') =' in function definition", "syntax: def f(a, b=1) = expr");
            goto def_fail;
        }
        bobc_ast_t *body = parse_expr(p);
        if (!body) goto def_fail;
        bobc_ast_t *n = ast_new(p->ctx, AST_STMT_DEF, t);
        if (!n) { bobc_ast_free(p->ctx, body); goto def_fail; }
        n->u.def.name = tok_copy_str(p->ctx, nt);
        n->u.def.params = params;
        n->u.def.defaults = defs;
        n->u.def.param_count = pc;
        n->u.def.body = body;
        return n;
def_fail:
        for (uint32_t k = 0; k < pc; ++k) {
            if (params[k]) bobc_free(p->ctx, params[k], strlen(params[k]) + 1);
            bobc_ast_free(p->ctx, defs[k]);
        }
        if (params) bobc_free(p->ctx, params, pc * sizeof(char *));
        if (defs) bobc_free(p->ctx, defs, pc * sizeof(bobc_ast_t *));
        return NULL;
    }

    if (t->kind == TOK_KW_ASSERT) {
        advance(p);
        bobc_ast_t *cond = parse_expr(p);
        if (!cond) return NULL;
        bobc_ast_t *msg = NULL;
        if (match(p, TOK_COMMA)) msg = parse_expr(p);
        bobc_ast_t *n = ast_new(p->ctx, AST_STMT_ASSERT, t);
        if (!n) { bobc_ast_free(p->ctx, cond); bobc_ast_free(p->ctx, msg); return NULL; }
        n->u.assert_s.cond = cond;
        n->u.assert_s.msg = msg;
        return n;
    }

    if (t->kind == TOK_IDENT && peek_at(p, 1)->kind == TOK_EQ) {
        const bobc_tok_t *nt = advance(p);
        advance(p); /* '=' */
        bobc_ast_t *e = parse_expr(p);
        if (!e) return NULL;
        bobc_ast_t *n = ast_new(p->ctx, AST_STMT_ASSIGN, nt);
        if (!n) { bobc_ast_free(p->ctx, e); return NULL; }
        n->u.assign.name = tok_copy_str(p->ctx, nt);
        if (!n->u.assign.name) { bobc_ast_free(p->ctx, e); bobc_free(p->ctx, n, sizeof(*n)); return NULL; }
        n->u.assign.expr = e;
        return n;
    }

    bobc_ast_t *e = parse_expr(p);
    if (!e) return NULL;
    bobc_ast_t *n = ast_new(p->ctx, AST_STMT_EXPR, t);
    if (!n) { bobc_ast_free(p->ctx, e); return NULL; }
    n->u.expr_s.expr = e;
    return n;
}

bobc_status_t bobc_parse_program(bobc_ctx_t *ctx, const bobc_tok_list_t *toks, bobc_program_t *out, bobc_doc_t *doc) {
    memset(out, 0, sizeof(*out));
    parser_t p = { ctx, toks->toks, toks->count, 0, doc, 0 };
    uint32_t cap = 0;

    while (peek(&p)->kind != TOK_EOF) {
        while (peek(&p)->kind == TOK_NL || peek(&p)->kind == TOK_SEMI) advance(&p);
        if (peek(&p)->kind == TOK_EOF) break;

        if (ctx->budget.max_statements > 0 && out->count >= ctx->budget.max_statements) {
            if (doc) bobc_doc_push_diag(doc, BOBC_ERR_BUDGET, peek(&p)->line, peek(&p)->col, false, "statement budget exceeded", "increase max_statements budget");
            bobc_program_free(ctx, out);
            return BOBC_ERR_BUDGET;
        }

        bobc_ast_t *s = parse_stmt(&p);
        if (!s) {
            bobc_program_free(ctx, out);
            return BOBC_ERR_SYNTAX;
        }
        if (out->count == cap) {
            uint32_t ncap = cap ? cap * 2u : 16u;
            bobc_ast_t **ns = (bobc_ast_t **)bobc_realloc(ctx, out->stmts, cap * sizeof(bobc_ast_t *), ncap * sizeof(bobc_ast_t *));
            if (!ns) { bobc_ast_free(ctx, s); bobc_program_free(ctx, out); return BOBC_ERR_OOM; }
            out->stmts = ns; cap = ncap;
        }
        out->stmts[out->count++] = s;

        if (peek(&p)->kind != TOK_EOF && peek(&p)->kind != TOK_NL && peek(&p)->kind != TOK_SEMI) {
            if (doc) bobc_doc_push_diag(doc, BOBC_ERR_SYNTAX, peek(&p)->line, peek(&p)->col, false, "unexpected token at end of statement", "separate statements with a newline or ';'");
            bobc_program_free(ctx, out);
            return BOBC_ERR_SYNTAX;
        }
    }
    return BOBC_OK;
}

bobc_status_t bobc_parse_expr_str(bobc_ctx_t *ctx, const char *src, bobc_ast_t **out_expr, bobc_doc_t *doc) {
    bobc_tok_list_t toks;
    bobc_status_t st = bobc_lex(ctx, src, strlen(src), &toks, doc);
    if (st != BOBC_OK) return st;
    parser_t p = { ctx, toks.toks, toks.count, 0, doc, 0 };
    *out_expr = parse_expr(&p);
    bobc_tok_list_free(ctx, &toks);
    return *out_expr ? BOBC_OK : BOBC_ERR_SYNTAX;
}
