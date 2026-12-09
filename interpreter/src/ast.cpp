#include "ast.h"
#include <stdio.h>

ASTNode* ast_node_new(NodeType type, Token* token) {
    size_t size = sizeof(ASTNode);
    switch (type) {
        case NODE_INTEGER: size = sizeof(IntegerLiteral); break;
        case NODE_FLOAT: size = sizeof(FloatLiteral); break;
        case NODE_STRING: size = sizeof(StringLiteral); break;
        case NODE_INTERPOLATED: size = sizeof(InterpolatedString); break;
        case NODE_BOOLEAN: size = sizeof(BooleanLiteral); break;
        case NODE_PREFIX: size = sizeof(PrefixExpression); break;
        case NODE_INFIX: size = sizeof(InfixExpression); break;
        case NODE_POWER: size = sizeof(PowerExpression); break;
        case NODE_IF: size = sizeof(IfExpression); break;
        case NODE_WHILE: size = sizeof(WhileExpression); break;
        case NODE_FOR: size = sizeof(ForExpression); break;
        case NODE_FOR_IN: size = sizeof(ForInExpression); break;
        case NODE_FUNCTION: size = sizeof(FunctionLiteral); break;
        case NODE_FUNC: size = sizeof(FuncDeclaration); break;
        case NODE_CALL: size = sizeof(CallExpression); break;
        case NODE_ARRAY: size = sizeof(ArrayLiteral); break;
        case NODE_INDEX: size = sizeof(IndexExpression); break;
        case NODE_CONST: size = sizeof(ConstStatement); break;
        case NODE_RETURN: size = sizeof(ReturnStatement); break;
        case NODE_BLOCK: size = sizeof(BlockStatement); break;
        case NODE_EXPRESSION: size = sizeof(ExpressionStatement); break;
        case NODE_ASSIGN: size = sizeof(AssignExpression); break;
        case NODE_COMPOUND_ASSIGN: size = sizeof(CompoundAssignExpression); break;
        case NODE_MATCH: size = sizeof(MatchExpression); break;
        case NODE_CASE: size = sizeof(CaseClause); break;
        case NODE_IMPORT: size = sizeof(ImportStatement); break;
        case NODE_MAP: size = sizeof(MapLiteral); break;
        case NODE_STRUCT: size = sizeof(StructDeclaration); break;
        case NODE_ENUM: size = sizeof(EnumDeclaration); break;
        case NODE_TRAIT: size = sizeof(TraitDeclaration); break;
        case NODE_IMPL: size = sizeof(ImplDeclaration); break;
        case NODE_TRY: size = sizeof(TryCatchExpression); break;
        case NODE_DEFER: size = sizeof(DeferStatement); break;
        case NODE_METHOD_CALL: size = sizeof(MethodCallExpression); break;
        case NODE_PROGRAM: size = sizeof(Program); break;
        default: size = sizeof(ASTNode); break;
    }
    ASTNode* node = static_cast<ASTNode*>(calloc(1, size));
    node->type = type;
    node->token = token;
    node->next = NULL;
    return node;
}

const char* ast_node_type_name(NodeType type) {
    switch (type) {
        case NODE_PROGRAM: return "Program";
        case NODE_IDENTIFIER: return "Identifier";
        case NODE_INTEGER: return "Integer";
        case NODE_FLOAT: return "Float";
        case NODE_STRING: return "String";
        case NODE_INTERPOLATED: return "Interpolated";
        case NODE_BOOLEAN: return "Boolean";
        case NODE_NULL: return "Null";
        case NODE_PREFIX: return "Prefix";
        case NODE_INFIX: return "Infix";
        case NODE_ASSIGN: return "Assign";
        case NODE_COMPOUND_ASSIGN: return "CompoundAssign";
        case NODE_BLOCK: return "Block";
        case NODE_IF: return "If";
        case NODE_WHILE: return "While";
        case NODE_FOR: return "For";
        case NODE_FOR_IN: return "ForIn";
        case NODE_FUNCTION: return "Function";
        case NODE_FUNC: return "Func";
        case NODE_CALL: return "Call";
        case NODE_ARRAY: return "Array";
        case NODE_INDEX: return "Index";
        case NODE_CONST: return "Const";
        case NODE_RETURN: return "Return";
        case NODE_BREAK: return "Break";
        case NODE_CONTINUE: return "Continue";
        case NODE_EXPRESSION: return "Expression";
        case NODE_MATCH: return "Match";
        case NODE_CASE: return "Case";
        case NODE_IMPORT: return "Import";
        case NODE_STRUCT: return "Struct";
        case NODE_ENUM: return "Enum";
        case NODE_TRAIT: return "Trait";
        case NODE_IMPL: return "Impl";
        case NODE_TRY: return "Try";
        case NODE_DEFER: return "Defer";
        case NODE_POWER: return "Power";
        case NODE_METHOD_CALL: return "MethodCall";
        default: return "Unknown";
    }
}

static void free_list(ASTNode* node) {
    while (node) {
        ASTNode* next = node->next;
        ast_node_free(node);
        node = next;
    }
}

void ast_node_free(ASTNode* node) {
    if (!node) return;

    switch (node->type) {
        case NODE_STRING: {
            StringLiteral* s = (StringLiteral*)node;
            free(s->value);
            break;
        }
        case NODE_INTERPOLATED: {
            InterpolatedString* s = (InterpolatedString*)node;
            free(s->value);
            free_list(s->expressions);
            break;
        }
        case NODE_PREFIX: {
            PrefixExpression* p = (PrefixExpression*)node;
            ast_node_free(p->operand);
            break;
        }
        case NODE_INFIX: {
            InfixExpression* i = (InfixExpression*)node;
            ast_node_free(i->left);
            ast_node_free(i->right);
            break;
        }
        case NODE_POWER: {
            PowerExpression* p = (PowerExpression*)node;
            ast_node_free(p->left);
            ast_node_free(p->right);
            break;
        }
        case NODE_IF: {
            IfExpression* ie = (IfExpression*)node;
            ast_node_free(ie->condition);
            ast_node_free(ie->consequence);
            ast_node_free(ie->alternative);
            break;
        }
        case NODE_WHILE: {
            WhileExpression* w = (WhileExpression*)node;
            ast_node_free(w->condition);
            ast_node_free(w->body);
            break;
        }
        case NODE_FOR: {
            ForExpression* f = (ForExpression*)node;
            ast_node_free(f->initializer);
            ast_node_free(f->condition);
            ast_node_free(f->increment);
            ast_node_free(f->body);
            break;
        }
        case NODE_FOR_IN: {
            ForInExpression* fi = (ForInExpression*)node;
            free(fi->variable);
            ast_node_free(fi->iterable);
            ast_node_free(fi->body);
            break;
        }
        case NODE_FUNCTION: {
            FunctionLiteral* fn = (FunctionLiteral*)node;
            free_list(fn->parameters);
            ast_node_free(fn->body);
            free(fn->name);   /* NULL for parse-time anonymous fn */
            if (fn->param_names) {
                for (int i = 0; i < fn->param_count; i++) free(fn->param_names[i]);
                free(fn->param_names);
            }
            /* param_defaults entries are freed with the owning declaration
             * (parse-time fn-expressions own their array, so free it here). */
            if (fn->param_defaults) {
                for (int i = 0; i < fn->param_count; i++) {
                    if (fn->param_defaults[i]) ast_node_free(fn->param_defaults[i]);
                }
                free(fn->param_defaults);
            }
            break;
        }
        case NODE_FUNC: {
            FuncDeclaration* fd = (FuncDeclaration*)node;
            free(fd->name);
            ast_node_free(fd->body);
            free(fd->rest_param_name);
            if (fd->param_names) {
                for (int i = 0; i < fd->param_count; i++) free(fd->param_names[i]);
                free(fd->param_names);
            }
            if (fd->param_defaults) {
                for (int i = 0; i < fd->param_count; i++) {
                    if (fd->param_defaults[i]) ast_node_free(fd->param_defaults[i]);
                }
                free(fd->param_defaults);
            }
            break;
        }
        case NODE_CALL: {
            CallExpression* c = (CallExpression*)node;
            ast_node_free(c->function);
            free_list(c->arguments);
            break;
        }
        case NODE_METHOD_CALL: {
            MethodCallExpression* mc = (MethodCallExpression*)node;
            ast_node_free(mc->object);
            free(mc->method);
            free_list(mc->arguments);
            break;
        }
        case NODE_ARRAY: {
            ArrayLiteral* a = (ArrayLiteral*)node;
            free_list(a->elements);
            break;
        }
        case NODE_INDEX: {
            IndexExpression* idx = (IndexExpression*)node;
            ast_node_free(idx->left);
            ast_node_free(idx->index);
            break;
        }
        case NODE_CONST: {
            ConstStatement* cs = (ConstStatement*)node;
            free(cs->name);
            ast_node_free(cs->value);
            break;
        }
        case NODE_RETURN: {
            ReturnStatement* r = (ReturnStatement*)node;
            ast_node_free(r->value);
            break;
        }
        case NODE_BLOCK: {
            BlockStatement* b = (BlockStatement*)node;
            free_list(b->statements);
            break;
        }
        case NODE_EXPRESSION: {
            ExpressionStatement* e = (ExpressionStatement*)node;
            ast_node_free(e->expression);
            break;
        }
        case NODE_ASSIGN: {
            AssignExpression* a = (AssignExpression*)node;
            ast_node_free(a->left);
            ast_node_free(a->value);
            break;
        }
        case NODE_COMPOUND_ASSIGN: {
            CompoundAssignExpression* ca = (CompoundAssignExpression*)node;
            ast_node_free(ca->target);
            ast_node_free(ca->value);
            break;
        }
        case NODE_MATCH: {
            MatchExpression* m = (MatchExpression*)node;
            ast_node_free(m->value);
            free_list(m->cases);
            ast_node_free(m->default_case);
            break;
        }
        case NODE_CASE: {
            CaseClause* c = (CaseClause*)node;
            ast_node_free(c->pattern);
            ast_node_free(c->body);
            break;
        }
        case NODE_IMPORT: {
            ImportStatement* imp = (ImportStatement*)node;
            free(imp->module_name);
            free(imp->import_lang);
            free(imp->import_path);
            free(imp->import_alias);
            if (imp->select_names) {
                for (int i = 0; i < imp->select_count; i++) free(imp->select_names[i]);
                free(imp->select_names);
            }
            free_list(imp->sub_modules);
            break;
        }
        case NODE_STRUCT: {
            StructDeclaration* s = (StructDeclaration*)node;
            free(s->name);
            free_list(s->fields);
            break;
        }
        case NODE_ENUM: {
            EnumDeclaration* e = (EnumDeclaration*)node;
            free(e->name);
            free_list(e->variants);
            break;
        }
        case NODE_TRAIT: {
            TraitDeclaration* t = (TraitDeclaration*)node;
            free(t->name);
            free_list(t->methods);
            break;
        }
        case NODE_IMPL: {
            ImplDeclaration* im = (ImplDeclaration*)node;
            free(im->trait_name);
            free(im->type_name);
            free_list(im->methods);
            break;
        }
        case NODE_TRY: {
            TryCatchExpression* tc = (TryCatchExpression*)node;
            ast_node_free(tc->try_body);
            ast_node_free(tc->catch_body);
            free(tc->error_var);
            break;
        }
        case NODE_DEFER: {
            DeferStatement* d = (DeferStatement*)node;
            ast_node_free(d->body);
            break;
        }
        case NODE_PROGRAM: {
            Program* p = (Program*)node;
            free_list(p->statements);
            break;
        }
        default:
            break;
    }
    free(node);
}
