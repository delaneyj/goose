#ifndef GOOSE_FRONTEND_H
#define GOOSE_FRONTEND_H

#include <stddef.h>

#ifdef __cplusplus
extern "C" {
#endif

typedef struct goose_frontend_options {
    const char *filename;
    const char *source;
    size_t source_len;
    const char *stdlib_dir;
    const char *exe_path;
    int standalone;
    int library;
    int debug;
    int debug_info;
    int opt_level;
    int want_header;
    const char *const *includes;
    size_t include_count;
    const char *const *defines;
    size_t define_count;
} goose_frontend_options;

typedef struct goose_frontend_result {
    char *c_code;
    size_t c_code_len;
    char *header;
    size_t header_len;
    char *error;
    size_t error_len;
} goose_frontend_result;

int goose_frontend_compile(const goose_frontend_options *options,
                           goose_frontend_result *result);
void goose_frontend_result_free(goose_frontend_result *result);

#ifdef __cplusplus
}
#endif

#endif
