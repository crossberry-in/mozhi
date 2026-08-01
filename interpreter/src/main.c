#include "interpreter.h"
#include <stdio.h>
#include <string.h>
#include <stdlib.h>

#define MAX_LINE 4096

static void repl(void) {
    Interpreter* interp = interpreter_new();
    char line[MAX_LINE];
    
    printf("Mozhi v2.0 (C++/ASM/Rust Implementation)\n");
    printf("Type 'exit' to quit\n\n");
    
    while (1) {
        printf(">> ");
        if (!fgets(line, sizeof(line), stdin)) break;
        
        line[strcspn(line, "\n")] = 0;
        
        if (strcmp(line, "exit") == 0 || strcmp(line, "quit") == 0) {
            break;
        }
        
        if (strlen(line) == 0) continue;
        
        Object* result = interpreter_run(interp, line);
        
        switch (result->type) {
            case OBJ_INT:
                printf("%d\n", result->as.int_val);
                break;
            case OBJ_FLOAT:
                printf("%g\n", result->as.float_val);
                break;
            case OBJ_STRING:
                printf("\"%s\"\n", result->as.string_val);
                break;
            case OBJ_BOOLEAN:
                printf("%s\n", result->as.bool_val ? "true" : "false");
                break;
            case OBJ_NULL:
                printf("null\n");
                break;
            case OBJ_ERROR:
                fprintf(stderr, "Error: %s\n", result->as.error.message);
                break;
            case OBJ_FUNCTION:
                printf("<function>\n");
                break;
            case OBJ_ARRAY:
                printf("<array>\n");
                break;
            default:
                printf("<object>\n");
                break;
        }
        
        /* Don't free result if it's a shared array reference (still owned by env). */
        if (result->type != OBJ_ARRAY) {
            object_free(result);
        }
    }
    
    interpreter_free(interp);
    printf("\n");
}

static char* read_file(const char* path) {
    FILE* file = fopen(path, "rb");
    if (!file) {
        fprintf(stderr, "Cannot open file: %s\n", path);
        return NULL;
    }
    
    fseek(file, 0, SEEK_END);
    long size = ftell(file);
    fseek(file, 0, SEEK_SET);
    
    char* buffer = malloc(size + 1);
    fread(buffer, 1, size, file);
    buffer[size] = 0;
    fclose(file);
    
    return buffer;
}

int main(int argc, char* argv[]) {
    if (argc < 2) {
        repl();
        return 0;
    }
    
    char* source = read_file(argv[1]);
    if (!source) return 1;
    
    Interpreter* interp = interpreter_new();
    Object* result = interpreter_run(interp, source);
    
    switch (result->type) {
        case OBJ_ERROR:
            fprintf(stderr, "Error: %s\n", result->as.error.message);
            break;
        case OBJ_INT:
            printf("%d\n", result->as.int_val);
            break;
        case OBJ_FLOAT:
            printf("%g\n", result->as.float_val);
            break;
        case OBJ_STRING:
            printf("%s\n", result->as.string_val);
            break;
        case OBJ_BOOLEAN:
            printf("%s\n", result->as.bool_val ? "true" : "false");
            break;
        case OBJ_NULL:
            break;
        default:
            break;
    }
    
    /* Don't free result if it's a shared array reference (still owned by env).
     * safe_free logic: arrays from identifier eval are raw env pointers. */
    if (result->type != OBJ_ARRAY) {
        object_free(result);
    }
    interpreter_free(interp);
    free(source);
    
    return 0;
}
