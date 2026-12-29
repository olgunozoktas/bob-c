#ifndef BOBC_LANG_H
#define BOBC_LANG_H

#include "core/internal.h"

typedef enum {
    TOK_EOF = 0,
    TOK_NL,
    TOK_NUM,
    TOK_STR,
    TOK_IDENT,
    TOK_LPAREN, TOK_RPAREN,
    TOK_LBRACK, TOK_RBRACK,
    TOK_COMMA, TOK_COLON, TOK_SEMI,
    TOK_PIPE,
    TOK_EQ, TOK_EQEQ, TOK_NEQ,
    TOK_LT, TOK_LE, TOK_GT, TOK_GE,
    TOK_PLUS, TOK_MINUS, TOK_STAR, TOK_SLASH, TOK_DSLASH, TOK_PERCENT, TOK_DSTAR,
    TOK_KW_DEF, TOK_KW_FOR, TOK_KW_IN, TOK_KW_IF, TOK_KW_ELSE,
    TOK_KW_AND, TOK_KW_OR, TOK_KW_NOT,
    TOK_KW_TRUE, TOK_KW_FALSE, TOK_KW_ASSERT
} bobc_tok_kind_t;

typedef struct {
    bobc_tok_kind_t kind;
    const char *start;
    uint32_t len;
    uint32_t line;
    uint32_t col;
    double num_val;
} bobc_tok_t;

typedef struct {
    bobc_tok_t *toks;
    uint32_t count;
    uint32_t cap;
} bobc_tok_list_t;

bobc_status_t bobc_lex(bobc_ctx_t *ctx, const char *src, size_t len, bobc_tok_list_t *out, bobc_doc_t *doc);
void bobc_tok_list_free(bobc_ctx_t *ctx, bobc_tok_list_t *list);

/* AST */
typedef enum {
    AST_NUM = 0,
    AST_BOOL,
    AST_STR,
    AST_IDENT,
    AST_UNARY,
    AST_BINOP,
    AST_TERNARY,
    AST_PIPE,
    AST_CALL,
    AST_LIST,
    AST_TUPLE,
    AST_COMP,
    AST_INDEX,
    AST_SLICE,
    AST_STMT_ASSIGN,
    AST_STMT_DEF,
    AST_STMT_ASSERT,
    AST_STMT_EXPR
} bobc_ast_kind_t;

typedef struct bobc_ast bobc_ast_t;

typedef struct {
    char *name; /* NULL for positional arg */
    bobc_ast_t *val;
} bobc_arg_t;

typedef struct {
    char **var_names;
    uint32_t var_count;
    bobc_ast_t *iter;
} bobc_comp_clause_t;

struct bobc_ast {
    bobc_ast_kind_t kind;
    uint32_t line;
    uint32_t col;
    union {
        double num;
        bool bval;
        char *str;
        struct { bobc_tok_kind_t op; bobc_ast_t *operand; } unary;
        struct { bobc_tok_kind_t op; bobc_ast_t *left; bobc_ast_t *right; } bin;
        struct { bobc_ast_t *then_e; bobc_ast_t *cond; bobc_ast_t *else_e; } ternary;
        struct { bobc_ast_t *left; bobc_ast_t *right; } pipe;
        struct { char *name; bobc_arg_t *args; uint32_t arg_count; } call;
        struct { bobc_ast_t **items; uint32_t count; } list;
        struct {
            bobc_ast_t *elem;
            bobc_comp_clause_t *clauses;
            uint32_t clause_count;
            bobc_ast_t *cond;
        } comp;
        struct { bobc_ast_t *obj; bobc_ast_t *idx; bobc_ast_t *end_idx; bool has_start; bool has_end; } index;
        struct { char *name; bobc_ast_t *expr; } assign;
        struct { char *name; char **params; bobc_ast_t **defaults; uint32_t param_count; bobc_ast_t *body; } def;
        struct { bobc_ast_t *cond; bobc_ast_t *msg; } assert_s;
        struct { bobc_ast_t *expr; } expr_s;
    } u;
};

typedef struct {
    bobc_ast_t **stmts;
    uint32_t count;
} bobc_program_t;

bobc_status_t bobc_parse_program(bobc_ctx_t *ctx, const bobc_tok_list_t *toks, bobc_program_t *out, bobc_doc_t *doc);
bobc_status_t bobc_parse_expr_str(bobc_ctx_t *ctx, const char *src, bobc_ast_t **out_expr, bobc_doc_t *doc);
void bobc_ast_free(bobc_ctx_t *ctx, bobc_ast_t *node);
void bobc_program_free(bobc_ctx_t *ctx, bobc_program_t *prog);

#endif /* BOBC_LANG_H */
