#ifndef OBJECT_H
#define OBJECT_H

#include "ast.h"
#include <stdlib.h>
#include <string.h>

typedef enum {
    OBJ_NULL,
    OBJ_INT,
    OBJ_FLOAT,
    OBJ_STRING,
    OBJ_BOOLEAN,
    OBJ_ARRAY,
    OBJ_FUNCTION,
    OBJ_BUILTIN,
    OBJ_RETURN,
    OBJ_ERROR,
    OBJ_BREAK,
    OBJ_CONTINUE,
    OBJ_CLASS,
    OBJ_INSTANCE,
    OBJ_MODULE,
} ObjectType;

typedef struct Object {
    ObjectType type;
    union {
        int int_val;
        double float_val;
        char* string_val;
        int bool_val;
        struct { struct Object** elements; int count; } array;
        struct {
            FunctionLiteral* def;
            struct Environment* env;
        } function;
        struct { char* name; } builtin;
        struct { struct Object* value; } return_val;
        struct { char* message; } error;
        struct {
            char* name;
            struct Object** methods;
            int method_count;
        } class;
        struct {
            char* class_name;
            struct Object** fields;
            int field_count;
            struct Object** methods;
            int method_count;
        } instance;
        struct {
            char* name;
            struct Environment* env;
        } module;
    } as;
    int ref_count;
} Object;

Object* object_new(ObjectType type);
Object* object_int_new(int value);
Object* object_float_new(double value);
Object* object_string_new(const char* value);
Object* object_boolean_new(int value);
Object* object_null_new(void);
Object* object_array_new(int count);
Object* object_function_new(FunctionLiteral* def, struct Environment* env);
Object* object_builtin_new(const char* name);
Object* object_return_new(Object* value);
Object* object_error_new(const char* message);
Object* object_module_new(const char* name, struct Environment* env);
void object_free(Object* obj);
Object* object_clone(Object* obj);
const char* object_type_name(ObjectType type);

typedef Object* (*BuiltinFn)(Object* args);

typedef struct {
    const char* name;
    BuiltinFn fn;
} Builtin;

extern Builtin builtins[];
extern int builtin_count;

#endif
