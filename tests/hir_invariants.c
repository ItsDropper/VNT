#include <vnt/ir.h>
#include <vnt/cfg.h>
#include <vnt/ir_lower.h>

#include <float.h>
#include <limits.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static int failures;

#define CHECK(condition, message) do { \
    if (!(condition)) { \
        fprintf(stderr, "FAIL: %s (line %d)\n", message, __LINE__); \
        ++failures; \
    } \
} while (0)

static AstNode *binary(int64_t left, int64_t right, BinaryOperator op) {
    return ast_create_binary(ast_create_integer(left), ast_create_integer(right), op);
}

static AstNode *program_with(AstNode *expression) {
    return ast_create_program(ast_create_print(expression));
}

static size_t find_role(const VntIrProgram *ir, size_t parent, VntIrEdgeRole role) {
    for (size_t child = ir->nodes[parent].first_child;
         child != VNT_IR_NO_NODE;
         child = ir->nodes[child].next_sibling) {
        if (ir->nodes[child].role == role) return child;
    }
    return VNT_IR_NO_NODE;
}

static int check_fold_case(AstNode *expression, VntIrOpcode expected_opcode,
                           int expected_integer, const char *label) {
    VntIrProgram ir = {0};
    AstNode *program = program_with(expression);
    if (!program) {
        fprintf(stderr, "FAIL: could not allocate AST for %s\n", label);
        return 0;
    }
    int ok = vnt_ir_lower(&ir, program);
    CHECK(ok, "lowering succeeds");
    if (!ok) {
        ast_free(program);
        vnt_ir_free(&ir);
        return 0;
    }

    /* HIR owns its payloads and stores no pointers into the source AST. */
    ast_free(program);
 
    ok = vnt_ir_optimize(&ir);
    CHECK(ok, "optimization succeeds without the source AST");
    size_t statement = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
    size_t value = statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
        : find_role(&ir, statement, VNT_IR_EDGE_VALUE);
    CHECK(value != VNT_IR_NO_NODE, "print expression exists after optimization");
    if (value != VNT_IR_NO_NODE) {
        CHECK(ir.nodes[value].opcode == expected_opcode, label);
        if (expected_opcode == VNT_IR_INTEGER)
            CHECK(ir.nodes[value].value.integer == expected_integer,
                  "folded integer has expected value");
        else if (expected_opcode == VNT_IR_BOOLEAN)
            CHECK(ir.nodes[value].value.boolean == expected_integer,
                  "folded boolean has expected value");
    }

    CHECK(vnt_ir_validate(&ir), "HIR validates after AST is freed");

    /* Running the optimizer again must be structurally stable. */
    size_t optimized_count = ir.node_count;
    CHECK(vnt_ir_optimize(&ir), "optimization is safe to run repeatedly");
    CHECK(ir.node_count == optimized_count,
          "a second optimization pass does not change stable HIR");
    CHECK(vnt_ir_validate(&ir), "HIR remains valid after repeated optimization");

    VntCfg cfg = {0};
    CHECK(vnt_cfg_build(&ir, &cfg), "CFG builds from optimized HIR");
    CHECK(vnt_cfg_validate(&cfg), "CFG validates after HIR optimization");
    vnt_cfg_free(&cfg);

    FILE *dump = tmpfile();
    CHECK(dump != NULL, "HIR dump stream can be created after AST destruction");
    if (dump) {
        vnt_ir_dump(&ir, dump);
        fclose(dump);
    }
    vnt_ir_free(&ir);
    return 1;
}

static void check_constant_propagation(void) {
    AstNode *statements = NULL;
    ast_append(&statements, ast_create_variable_declaration("base", ast_create_integer(4)));
    ast_append(&statements,
        ast_create_variable_declaration("copy",
            ast_create_binary(ast_create_variable("base"), ast_create_integer(3),
                              BINARY_ADD)));
    ast_append(&statements, ast_create_print(ast_create_variable("copy")));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "constant-propagation AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "constant-propagation HIR lowering succeeds");
    ast_free(program);
    if (ir.nodes) {
        CHECK(vnt_ir_optimize(&ir), "constant propagation optimization succeeds");
        size_t declaration = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
        size_t copy_decl = declaration == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : ir.nodes[declaration].next_sibling;
        size_t print = copy_decl == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : ir.nodes[copy_decl].next_sibling;
        size_t value = print == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : find_role(&ir, print, VNT_IR_EDGE_VALUE);
        CHECK(value != VNT_IR_NO_NODE, "propagated print expression remains present");
        if (value != VNT_IR_NO_NODE) {
            CHECK(ir.nodes[value].opcode == VNT_IR_INTEGER,
                  "constant propagation removes the variable read");
            CHECK(ir.nodes[value].value.integer == 7,
                  "propagated expression folds to the expected constant");
        }
        CHECK(vnt_ir_validate(&ir), "constant-propagated HIR validates");
    }
    vnt_ir_free(&ir);
}

static void check_branch_fact_intersection(void) {
    AstNode *statements = NULL;
    ast_append(&statements,
        ast_create_variable_declaration("condition", ast_create_string("runtime")));
    ast_append(&statements,
        ast_create_variable_declaration("stable", ast_create_integer(73)));
    ast_append(&statements,
        ast_create_if(ast_create_variable("condition"),
                      ast_create_print(ast_create_integer(1)),
                      ast_create_print(ast_create_integer(2))));
    ast_append(&statements, ast_create_print(ast_create_variable("stable")));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "branch-intersection AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "branch-intersection HIR lowering succeeds");
    ast_free(program);
    if (ir.nodes) {
        CHECK(vnt_ir_optimize(&ir), "branch-intersection optimization succeeds");
        size_t statement = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
        statement = statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : ir.nodes[statement].next_sibling;
        statement = statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : ir.nodes[statement].next_sibling;
        statement = statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : ir.nodes[statement].next_sibling;
        size_t value = statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : find_role(&ir, statement, VNT_IR_EDGE_VALUE);
        CHECK(value != VNT_IR_NO_NODE, "post-branch stable read remains present");
        if (value != VNT_IR_NO_NODE) {
            CHECK(ir.nodes[value].opcode == VNT_IR_INTEGER &&
                  ir.nodes[value].value.integer == 73,
                  "facts unchanged across both branches remain available");
        }
        CHECK(vnt_ir_validate(&ir), "intersected branch facts leave valid HIR");
    }
    vnt_ir_free(&ir);

    statements = NULL;
    ast_append(&statements,
        ast_create_variable_declaration("condition", ast_create_string("runtime")));
    ast_append(&statements,
        ast_create_variable_declaration("changed", ast_create_integer(73)));
    ast_append(&statements,
        ast_create_if(ast_create_variable("condition"),
            ast_create_assignment(ast_create_variable("changed"), ast_create_integer(1)),
            ast_create_assignment(ast_create_variable("changed"), ast_create_integer(2))));
    ast_append(&statements, ast_create_print(ast_create_variable("changed")));
    program = ast_create_program(statements);
    ir = (VntIrProgram){0};
    CHECK(program != NULL, "divergent-branch AST allocated");
    if (program) {
        CHECK(vnt_ir_lower(&ir, program), "divergent-branch HIR lowering succeeds");
        ast_free(program);
        if (ir.nodes) {
            CHECK(vnt_ir_optimize(&ir), "divergent-branch optimization succeeds");
            size_t divergent_statement = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
            divergent_statement = divergent_statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
                : ir.nodes[divergent_statement].next_sibling;
            divergent_statement = divergent_statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
                : ir.nodes[divergent_statement].next_sibling;
            divergent_statement = divergent_statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
                : ir.nodes[divergent_statement].next_sibling;
            size_t divergent_value = divergent_statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
                : find_role(&ir, divergent_statement, VNT_IR_EDGE_VALUE);
            CHECK(divergent_value != VNT_IR_NO_NODE, "divergent post-branch read remains present");
            if (divergent_value != VNT_IR_NO_NODE)
                CHECK(ir.nodes[divergent_value].opcode == VNT_IR_VARIABLE,
                      "facts that differ between branches are discarded");
            CHECK(vnt_ir_validate(&ir), "divergent branch HIR validates");
        }
    }
    vnt_ir_free(&ir);
}

static void check_copy_propagation(void) {
    AstNode *statements = NULL;
    ast_append(&statements,
        ast_create_variable_declaration("source", ast_create_string("dynamic")));
    ast_append(&statements,
        ast_create_variable_declaration("alias", ast_create_variable("source")));
    ast_append(&statements, ast_create_print(ast_create_variable("alias")));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "copy-propagation AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "copy-propagation HIR lowering succeeds");
    ast_free(program);
    if (ir.nodes) {
        CHECK(vnt_ir_optimize(&ir), "copy propagation optimization succeeds");
        size_t source = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
        size_t alias = source == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : ir.nodes[source].next_sibling;
        const char *source_key = source == VNT_IR_NO_NODE ? NULL
            : ir.nodes[source].value.text;
        size_t print = alias == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : ir.nodes[alias].next_sibling;
        size_t value = print == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : find_role(&ir, print, VNT_IR_EDGE_VALUE);
        CHECK(value != VNT_IR_NO_NODE, "copy-propagated print operand remains present");
        if (value != VNT_IR_NO_NODE) {
            CHECK(ir.nodes[value].opcode == VNT_IR_VARIABLE,
                  "copy propagation retains a dynamic source read");
            CHECK(source_key && !strcmp(ir.nodes[value].value.text, source_key),
                  "copy propagation redirects alias reads to their source");
        }
        CHECK(vnt_ir_validate(&ir), "copy-propagated HIR validates");
    }
    vnt_ir_free(&ir);

    /* A copy is a snapshot of the source value, not a live reference. */
    statements = NULL;
    ast_append(&statements,
        ast_create_variable_declaration("source", ast_create_string("before")));
    ast_append(&statements,
        ast_create_variable_declaration("alias", ast_create_variable("source")));
    ast_append(&statements,
        ast_create_assignment(ast_create_variable("source"), ast_create_string("after")));
    ast_append(&statements, ast_create_print(ast_create_variable("alias")));
    program = ast_create_program(statements);
    ir = (VntIrProgram){0};
    CHECK(program != NULL, "copy-invalidation AST allocated");
    if (program) {
        CHECK(vnt_ir_lower(&ir, program), "copy-invalidation HIR lowering succeeds");
        ast_free(program);
        if (ir.nodes) {
            CHECK(vnt_ir_optimize(&ir), "copy invalidation optimization succeeds");
            size_t statement = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
            for (int i = 0; i < 3 && statement != VNT_IR_NO_NODE; ++i)
                statement = ir.nodes[statement].next_sibling;
            size_t alias_declaration = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
            if (alias_declaration != VNT_IR_NO_NODE)
                alias_declaration = ir.nodes[alias_declaration].next_sibling;
            const char *alias_key = alias_declaration == VNT_IR_NO_NODE ? NULL
                : ir.nodes[alias_declaration].value.text;
            size_t value = statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
                : find_role(&ir, statement, VNT_IR_EDGE_VALUE);
            CHECK(value != VNT_IR_NO_NODE, "invalidated alias read remains present");
            if (value != VNT_IR_NO_NODE) {
                CHECK(ir.nodes[value].opcode == VNT_IR_VARIABLE,
                      "writing the source prevents stale copy substitution");
                CHECK(alias_key && !strcmp(ir.nodes[value].value.text, alias_key),
                      "invalidated alias still reads its own stored value");
            }
            CHECK(vnt_ir_validate(&ir), "copy-invalidation HIR validates");
        }
        vnt_ir_free(&ir);
    }
}

static void check_copy_propagation_through_assignment(void) {
    AstNode *statements = NULL;
    ast_append(&statements,
        ast_create_variable_declaration("source", ast_create_string("dynamic")));
    ast_append(&statements,
        ast_create_variable_declaration("alias", ast_create_string("initial")));
    ast_append(&statements,
        ast_create_assignment(ast_create_variable("alias"), ast_create_variable("source")));
    ast_append(&statements, ast_create_print(ast_create_variable("alias")));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "assignment-copy AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "assignment-copy HIR lowering succeeds");
    ast_free(program);
    if (ir.nodes) {
        CHECK(vnt_ir_optimize(&ir), "assignment copy propagation succeeds");
        size_t statement = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
        for (int i = 0; i < 3 && statement != VNT_IR_NO_NODE; ++i)
            statement = ir.nodes[statement].next_sibling;
        size_t source_declaration = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
        const char *source_key = source_declaration == VNT_IR_NO_NODE ? NULL
            : ir.nodes[source_declaration].value.text;
        size_t value = statement == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : find_role(&ir, statement, VNT_IR_EDGE_VALUE);
        CHECK(value != VNT_IR_NO_NODE, "assignment copy-propagated read remains present");
        if (value != VNT_IR_NO_NODE) {
            CHECK(ir.nodes[value].opcode == VNT_IR_VARIABLE,
                  "assignment copy propagation preserves dynamic values");
            CHECK(source_key && !strcmp(ir.nodes[value].value.text, source_key),
                  "assignment copy propagation redirects the read to its source");
        }
        CHECK(vnt_ir_validate(&ir), "assignment copy-propagated HIR validates");
    }
    vnt_ir_free(&ir);
}

static void check_rejects_missing_text_payload(void) {
    AstNode *program = program_with(ast_create_string("payload"));
    VntIrProgram ir = {0};
    CHECK(vnt_ir_lower(&ir, program), "string test lowers");
    if (ir.nodes) {
        for (size_t i = 0; i < ir.node_count; ++i) {
            if (ir.nodes[i].opcode == VNT_IR_STRING) {
                char *owned_text = ir.nodes[i].value.text;
                ir.nodes[i].value.text = NULL;
                CHECK(!vnt_ir_validate(&ir), "validation rejects a string node without text");
                ir.nodes[i].value.text = owned_text;
                break;
            }
        }
    }
    vnt_ir_free(&ir);
    ast_free(program);
}

static void check_rejects_disconnected_cycle(void) {
    AstNode *program = program_with(ast_create_integer(1));
    VntIrProgram ir = {0};
    CHECK(vnt_ir_lower(&ir, program), "cycle test lowers");
    if (!ir.nodes) { ast_free(program); return; }

    size_t old_count = ir.node_count;
    size_t needed = old_count + 2;
    if (ir.node_capacity < needed) {
        VntIrNode *nodes = realloc(ir.nodes, needed * sizeof(*nodes));
        if (!nodes) {
            CHECK(0, "cycle test allocates nodes");
            vnt_ir_free(&ir);
            ast_free(program);
            return;
        }
        ir.nodes = nodes;
        ir.node_capacity = needed;
    }
    memset(&ir.nodes[old_count], 0, 2 * sizeof(*ir.nodes));
    for (size_t i = old_count; i < needed; ++i) {
        ir.nodes[i].opcode = VNT_IR_PROGRAM;
        ir.nodes[i].role = VNT_IR_EDGE_STATEMENT;
        ir.nodes[i].first_child = ir.nodes[i].last_child =
            ir.nodes[i].next_sibling = VNT_IR_NO_NODE;
    }
    ir.node_count = needed;
    ir.nodes[old_count].first_child = ir.nodes[old_count].last_child = old_count + 1;
    ir.nodes[old_count].child_count = 1;
    ir.nodes[old_count + 1].first_child = ir.nodes[old_count + 1].last_child = old_count;
    ir.nodes[old_count + 1].child_count = 1;
    CHECK(!vnt_ir_validate(&ir), "validation rejects disconnected cycles");
    vnt_ir_free(&ir);
    ast_free(program);
}


static void check_cfg_prunes_unreachable_statements(void) {
    AstNode *body = NULL;
    ast_append(&body, ast_create_print(ast_create_integer(1)));
    ast_append(&body, ast_create_return(ast_create_integer(2)));
    ast_append(&body, ast_create_print(ast_create_integer(3)));
    AstNode *program = ast_create_program(
        ast_create_function_declaration("cfg_unreachable", NULL, 0, body));
    VntIrProgram ir = {0};
    CHECK(program != NULL, "unreachable-block AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "unreachable-block HIR lowering succeeds");
    if (ir.nodes) {
        VntCfg cfg = {0};
        CHECK(vnt_cfg_build(&ir, &cfg), "CFG construction succeeds with dead statements");
        CHECK(cfg.block_count == 3,
              "CFG pruning removes the statement after an unconditional return");
        CHECK(vnt_cfg_validate(&cfg), "pruned CFG validates");
        vnt_cfg_free(&cfg);
    }
    vnt_ir_free(&ir);
    ast_free(program);
}

static void check_cfg_constant_branch_pruning(void) {
    AstNode *statements = NULL;
    ast_append(&statements,
        ast_create_if(ast_create_boolean(1),
                      ast_create_print(ast_create_integer(11)),
                      ast_create_print(ast_create_integer(22))));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "constant-CFG-branch AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "constant-CFG-branch HIR lowering succeeds");
    if (ir.nodes) {
        VntCfg cfg = {0};
        CHECK(vnt_cfg_build(&ir, &cfg),
              "CFG simplifies literal boolean branch conditions");
        if (cfg.blocks) {
            CHECK(cfg.block_count == 3,
                  "constant branch pruning removes the unreachable arm");
            CHECK(vnt_cfg_validate(&cfg),
                  "CFG remains valid after constant branch pruning");
            int saw_synthetic_jump = 0;
            for (size_t i = 0; i < cfg.block_count; ++i) {
                const VntCfgBlock *block = &cfg.blocks[i];
                if (block->terminator == VNT_CFG_JUMP &&
                    block->instruction == VNT_IR_NO_NODE)
                    saw_synthetic_jump = 1;
            }
            CHECK(saw_synthetic_jump,
                  "folded branch is represented by a synthetic jump");
            for (size_t i = 0; i < cfg.block_count; ++i) {
                VntCfgBlock *block = &cfg.blocks[i];
                if (block->terminator != VNT_CFG_FALLTHROUGH) continue;
                size_t saved_instruction = block->instruction;
                block->instruction = VNT_IR_NO_NODE;
                CHECK(!vnt_cfg_validate(&cfg),
                      "CFG validator rejects fallthrough blocks without instructions");
                block->instruction = saved_instruction;
                break;
            }
            CHECK(vnt_cfg_validate(&cfg),
                  "restored CFG validates after malformed-graph negative test");
        }
        vnt_cfg_free(&cfg);
    }
    vnt_ir_free(&ir);
    ast_free(program);
}

static void check_cfg_control_flow(void) {
    AstNode *statements = NULL;
    ast_append(&statements,
        ast_create_if(ast_create_boolean(1),
                      ast_create_print(ast_create_integer(10)),
                      ast_create_print(ast_create_integer(20))));
    ast_append(&statements,
        ast_create_while(ast_create_boolean(1), ast_create_break()));
    ast_append(&statements,
        ast_create_function_declaration("cfg_function", NULL, 0,
                                        ast_create_return(ast_create_integer(7))));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "CFG control-flow AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "CFG control-flow HIR lowering succeeds");
    if (ir.nodes) {
        VntCfg cfg = {0};
        CHECK(vnt_cfg_build(&ir, &cfg), "CFG handles if, while, break, and function bodies");
        CHECK(vnt_cfg_validate(&cfg), "control-flow graph has valid edges");
        CHECK(cfg.entry_count == 2, "main and function have separate CFG entries");
        vnt_cfg_free(&cfg);
    }
    vnt_ir_free(&ir);
    ast_free(program);
}


static int replace_node_text(char **slot, const char *value) {
    size_t length = strlen(value);
    char *copy = malloc(length + 1);
    if (!copy) return 0;
    memcpy(copy, value, length + 1);
    free(*slot);
    *slot = copy;
    return 1;
}

static int make_assignment_to_symbol(VntIrNode *node, const char *symbol) {
    node->opcode = VNT_IR_REASSIGN;
    return replace_node_text(&node->value.text, symbol);
}

static int remove_initialization(VntIrNode *node) {
    free(node->value.text);
    node->value.text = NULL;
    node->opcode = VNT_IR_PRINT;
    return 1;
}


static void check_cfg_liveness(void) {
    AstNode *statements = NULL;
    ast_append(&statements, ast_create_variable_declaration("live_x", ast_create_integer(41)));
    ast_append(&statements, ast_create_print(ast_create_variable("live_x")));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "liveness AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "liveness HIR lowering succeeds");
    if (ir.nodes) {
        VntCfg cfg = {0};
        CHECK(vnt_cfg_build(&ir, &cfg), "liveness CFG builds");
        VntCfgLiveness analysis = {0};
        if (cfg.blocks) {
            CHECK(vnt_cfg_compute_liveness(&ir, &cfg, &analysis),
                  "backward variable liveness analysis succeeds");
            if (analysis.live_in && analysis.live_out) {
                size_t decl = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
                size_t print = decl == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
                    : ir.nodes[decl].next_sibling;
                size_t decl_block = VNT_IR_NO_NODE, print_block = VNT_IR_NO_NODE;
                for (size_t b = 0; b < cfg.block_count; ++b) {
                    if (cfg.blocks[b].instruction == decl) decl_block = b;
                    if (cfg.blocks[b].instruction == print) print_block = b;
                }
                CHECK(decl != VNT_IR_NO_NODE && print != VNT_IR_NO_NODE &&
                      decl_block != VNT_IR_NO_NODE && print_block != VNT_IR_NO_NODE,
                      "liveness statements map to CFG blocks");
                if (decl_block != VNT_IR_NO_NODE && print_block != VNT_IR_NO_NODE) {
                    const char *name = ir.nodes[decl].value.text;
                    CHECK(!vnt_cfg_variable_live_in(&analysis, decl_block, name),
                          "defined variable is not live before its declaration");
                    CHECK(vnt_cfg_variable_live_out(&analysis, decl_block, name),
                          "variable remains live after declaration until its read");
                    CHECK(vnt_cfg_variable_live_in(&analysis, print_block, name),
                          "variable is live into the block that reads it");
                    CHECK(!vnt_cfg_variable_live_out(&analysis, print_block, name),
                          "variable is dead after its final read");
                }
            }
            vnt_cfg_liveness_free(&analysis);
            vnt_cfg_free(&cfg);
        }
    }
    vnt_ir_free(&ir);
    ast_free(program);
}

static void check_cfg_definite_assignment(void) {
    /* A value assigned on only one incoming branch must not count as
       definitely initialized after the merge. */
    AstNode *statements = NULL;
    ast_append(&statements, ast_create_variable_declaration("x", ast_create_integer(1)));
    ast_append(&statements,
        ast_create_if(ast_create_binary(ast_create_integer(1), ast_create_integer(2), BINARY_LESS),
                      ast_create_variable_declaration("x", ast_create_integer(2)),
                      ast_create_print(ast_create_integer(3))));
    ast_append(&statements, ast_create_print(ast_create_variable("x")));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "definite-assignment AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "definite-assignment HIR lowering succeeds");
    if (ir.nodes) {
        size_t root_decl = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
        size_t if_node = root_decl == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : ir.nodes[root_decl].next_sibling;
        size_t then_decl = if_node == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : find_role(&ir, if_node, VNT_IR_EDGE_THEN);
        char *key = NULL;
        if (root_decl != VNT_IR_NO_NODE && ir.nodes[root_decl].value.text) {
            size_t length = strlen(ir.nodes[root_decl].value.text);
            key = malloc(length + 1);
            if (key) memcpy(key, ir.nodes[root_decl].value.text, length + 1);
        }
        CHECK(root_decl != VNT_IR_NO_NODE && if_node != VNT_IR_NO_NODE &&
              then_decl != VNT_IR_NO_NODE && key != NULL,
              "one-branch assignment HIR nodes located");
        if (key && then_decl != VNT_IR_NO_NODE &&
            remove_initialization(&ir.nodes[root_decl]) &&
            make_assignment_to_symbol(&ir.nodes[then_decl], key)) {
            VntCfg cfg = {0};
            char diagnostic[256];
            CHECK(vnt_cfg_build(&ir, &cfg), "one-branch CFG builds");
            if (cfg.blocks) {
                CHECK(!vnt_cfg_check_definite_assignment(&ir, &cfg, diagnostic,
                                                         sizeof(diagnostic)),
                      "one-branch initialization is rejected at the merge");
                CHECK(strstr(diagnostic, "x") != NULL,
                      "definite-assignment diagnostic names the variable");
                vnt_cfg_free(&cfg);
            }
        } else {
            CHECK(0, "one-branch assignments receive stable symbol identity");
        }
        free(key);
    }
    vnt_ir_free(&ir);
    ast_free(program);

    /* When both branches assign the same outer binding, the merge is safe. */
    statements = NULL;
    ast_append(&statements, ast_create_variable_declaration("x", ast_create_integer(1)));
    ast_append(&statements,
        ast_create_if(ast_create_binary(ast_create_integer(1), ast_create_integer(2), BINARY_LESS),
                      ast_create_variable_declaration("x", ast_create_integer(2)),
                      ast_create_variable_declaration("x", ast_create_integer(3))));
    ast_append(&statements, ast_create_print(ast_create_variable("x")));
    program = ast_create_program(statements);
    memset(&ir, 0, sizeof(ir));
    CHECK(program != NULL, "all-paths-initialize AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "all-paths-initialize HIR lowering succeeds");
    if (ir.nodes) {
        size_t root_decl = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
        size_t if_node = root_decl == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : ir.nodes[root_decl].next_sibling;
        size_t then_decl = if_node == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : find_role(&ir, if_node, VNT_IR_EDGE_THEN);
        size_t else_decl = if_node == VNT_IR_NO_NODE ? VNT_IR_NO_NODE
            : find_role(&ir, if_node, VNT_IR_EDGE_ELSE);
        char *key = NULL;
        if (root_decl != VNT_IR_NO_NODE && ir.nodes[root_decl].value.text) {
            size_t length = strlen(ir.nodes[root_decl].value.text);
            key = malloc(length + 1);
            if (key) memcpy(key, ir.nodes[root_decl].value.text, length + 1);
        }
        CHECK(root_decl != VNT_IR_NO_NODE && then_decl != VNT_IR_NO_NODE &&
              else_decl != VNT_IR_NO_NODE && key != NULL,
              "both-branch assignment HIR nodes located");
        if (key && then_decl != VNT_IR_NO_NODE && else_decl != VNT_IR_NO_NODE &&
            remove_initialization(&ir.nodes[root_decl]) &&
            make_assignment_to_symbol(&ir.nodes[then_decl], key) &&
            make_assignment_to_symbol(&ir.nodes[else_decl], key)) {
            VntCfg cfg = {0};
            char diagnostic[256];
            CHECK(vnt_cfg_build(&ir, &cfg), "all-paths CFG builds");
            if (cfg.blocks) {
                CHECK(vnt_cfg_check_definite_assignment(&ir, &cfg, diagnostic,
                                                        sizeof(diagnostic)),
                      "assignment on every branch passes definite-assignment analysis");
                vnt_cfg_free(&cfg);
            }
        } else {
            CHECK(0, "both-branch assignments receive stable symbol identity");
        }
        free(key);
    }
    vnt_ir_free(&ir);
    ast_free(program);
}


static void check_cfg_uninitialized_declaration(void) {
    AstNode *statements = NULL;
    AstNode *declaration = ast_create_variable_declaration("uninitialized", NULL);
    ast_append(&statements, declaration);
    ast_append(&statements, ast_create_print(ast_create_variable("uninitialized")));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "uninitialized-declaration AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "uninitialized-declaration HIR lowering succeeds");
    if (ir.nodes) {
        VntCfg cfg = {0};
        char diagnostic[256] = {0};
        CHECK(vnt_cfg_build(&ir, &cfg), "uninitialized-declaration CFG builds");
        if (cfg.blocks) {
            CHECK(!vnt_cfg_check_definite_assignment(&ir, &cfg, diagnostic,
                                                     sizeof(diagnostic)),
                  "a declaration without an initializer does not define its variable");
            CHECK(strstr(diagnostic, "uninitialized") != NULL,
                  "uninitialized-read diagnostic identifies the variable");
            vnt_cfg_free(&cfg);
        }
    }
    vnt_ir_free(&ir);
    ast_free(program);

    /* A later reassignment initializes the same binding and makes its read safe. */
    statements = NULL;
    declaration = ast_create_variable_declaration("assigned_later", NULL);
    AstNode *assignment =
        ast_create_variable_declaration("assigned_later", ast_create_integer(9));
    CHECK(declaration != NULL && assignment != NULL,
          "declaration and reassignment AST nodes allocated");
    if (!declaration || !assignment) {
        ast_free(declaration);
        ast_free(assignment);
        return;
    }
    assignment->variable_declaration.is_reassignment = 1;
    ast_append(&statements, declaration);
    ast_append(&statements, assignment);
    ast_append(&statements, ast_create_print(ast_create_variable("assigned_later")));
    program = ast_create_program(statements);
    memset(&ir, 0, sizeof(ir));
    CHECK(program != NULL, "later-assignment AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "later-assignment HIR lowering succeeds");
    if (ir.nodes) {
        VntCfg cfg = {0};
        char diagnostic[256] = {0};
        CHECK(vnt_cfg_build(&ir, &cfg), "later-assignment CFG builds");
        if (cfg.blocks) {
            CHECK(vnt_cfg_check_definite_assignment(&ir, &cfg, diagnostic,
                                                    sizeof(diagnostic)),
                  "a reassignment initializes a previously uninitialized binding");
            vnt_cfg_free(&cfg);
        }
    }
    vnt_ir_free(&ir);
    ast_free(program);

    /* Function entry seeds may include globals only when their declarations
       have initializers. An uninitialized global must not become initialized
       merely because the read occurs inside a function. */
    statements = NULL;
    declaration = ast_create_variable_declaration("uninitialized_global", NULL);
    AstNode *global_reader_body =
        ast_create_print(ast_create_variable("uninitialized_global"));
    AstNode *global_reader =
        ast_create_function_declaration("read_uninitialized_global", NULL, 0,
                                        global_reader_body);
    CHECK(declaration != NULL && global_reader != NULL,
          "uninitialized-global function AST allocated");
    if (!declaration || !global_reader) {
        ast_free(declaration);
        ast_free(global_reader);
        return;
    }
    ast_append(&statements, declaration);
    ast_append(&statements, global_reader);
    program = ast_create_program(statements);
    memset(&ir, 0, sizeof(ir));
    CHECK(program != NULL, "uninitialized-global program AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program),
          "uninitialized-global HIR lowering succeeds");
    if (ir.nodes) {
        VntCfg cfg = {0};
        char diagnostic[256] = {0};
        CHECK(vnt_cfg_build(&ir, &cfg),
              "uninitialized-global function CFG builds");
        if (cfg.blocks) {
            CHECK(!vnt_cfg_check_definite_assignment(&ir, &cfg, diagnostic,
                                                     sizeof(diagnostic)),
                  "function entry does not treat an uninitialized global as initialized");
            CHECK(strstr(diagnostic, "uninitialized_global") != NULL,
                  "function global-read diagnostic identifies the variable");
            vnt_cfg_free(&cfg);
        }
    }
    vnt_ir_free(&ir);
    ast_free(program);
}


static void check_cfg_initialized_global_reads(void) {
    AstNode *statements = NULL;
    ast_append(&statements,
        ast_create_variable_declaration("initialized_global", ast_create_integer(42)));
    AstNode *body = ast_create_print(ast_create_variable("initialized_global"));
    AstNode *function =
        ast_create_function_declaration("read_initialized_global", NULL, 0, body);
    CHECK(function != NULL, "initialized-global function AST allocated");
    if (!function) {
        ast_free(body);
        ast_free(statements);
        return;
    }
    ast_append(&statements, function);
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "initialized-global program AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program),
          "initialized-global HIR lowering succeeds");
    if (ir.nodes) {
        VntCfg cfg = {0};
        char diagnostic[256] = {0};
        CHECK(vnt_cfg_build(&ir, &cfg),
              "initialized-global function CFG builds");
        if (cfg.blocks) {
            CHECK(vnt_cfg_check_definite_assignment(&ir, &cfg, diagnostic,
                                                    sizeof(diagnostic)),
                  "initialized root globals remain initialized at function entries");
            vnt_cfg_free(&cfg);
        }
    }
    vnt_ir_free(&ir);
    ast_free(program);
}


static void check_call_invalidates_constants_before_later_operands(void) {
    AstNode *statements = NULL;
    AstNode *function_body = NULL;
    ast_append(&statements, ast_create_variable_declaration("call_order_value",
                                                            ast_create_integer(1)));

    AstNode *mutation =
        ast_create_variable_declaration("call_order_value", ast_create_integer(2));
    CHECK(mutation != NULL, "call-order mutation AST allocated");
    if (!mutation) return;
    mutation->variable_declaration.is_reassignment = 1;
    ast_append(&function_body, mutation);
    ast_append(&function_body, ast_create_return(ast_create_integer(0)));
    AstNode *function =
        ast_create_function_declaration("mutate_call_order_value", NULL, 0,
                                        function_body);
    CHECK(function != NULL, "call-order mutation function allocated");
    if (!function) {
        ast_free(function_body);
        ast_free(statements);
        return;
    }
    ast_append(&statements, function);

    AstNode *call = ast_create_function_call("mutate_call_order_value", NULL, 0);
    AstNode *expression = ast_create_binary(call,
        ast_create_variable("call_order_value"), BINARY_ADD);
    ast_append(&statements, ast_create_print(expression));
    AstNode *program = ast_create_program(statements);
    VntIrProgram ir = {0};
    CHECK(program != NULL, "call-order optimizer AST allocated");
    if (!program) return;
    CHECK(vnt_ir_lower(&ir, program), "call-order optimizer HIR lowering succeeds");
    if (ir.nodes) {
        CHECK(vnt_ir_optimize(&ir), "call-order optimizer pass succeeds");
        size_t global_decl = find_role(&ir, ir.root, VNT_IR_EDGE_STATEMENT);
        size_t function_node = global_decl == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : ir.nodes[global_decl].next_sibling;
        size_t print = function_node == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : ir.nodes[function_node].next_sibling;
        size_t value = print == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : find_role(&ir, print, VNT_IR_EDGE_VALUE);
        size_t left = value == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : find_role(&ir, value, VNT_IR_EDGE_LEFT);
        size_t right = value == VNT_IR_NO_NODE
            ? VNT_IR_NO_NODE : find_role(&ir, value, VNT_IR_EDGE_RIGHT);
        CHECK(value != VNT_IR_NO_NODE && ir.nodes[value].opcode == VNT_IR_BINARY,
              "call-order expression remains a binary operation");
        CHECK(left != VNT_IR_NO_NODE && ir.nodes[left].opcode == VNT_IR_CALL,
              "side-effecting function call remains the first operand");
        CHECK(right != VNT_IR_NO_NODE && ir.nodes[right].opcode == VNT_IR_VARIABLE,
              "variable read after a call is not replaced with a stale constant");
        CHECK(vnt_ir_validate(&ir), "call-order optimized HIR validates");
    }
    vnt_ir_free(&ir);
    ast_free(program);
}


int main(void) {
    check_fold_case(binary(2, 3, BINARY_ADD), VNT_IR_INTEGER, 5,
                    "safe integer addition folds");
    check_fold_case(ast_create_unary(ast_create_integer(7), UNARY_NEGATE),
                    VNT_IR_INTEGER, -7, "safe unary integer negation folds");
    check_fold_case(ast_create_unary(ast_create_boolean(0), UNARY_NOT),
                    VNT_IR_BOOLEAN, 1, "boolean negation folds");
    check_fold_case(ast_create_unary(ast_create_integer(INT64_MIN), UNARY_NEGATE),
                    VNT_IR_UNARY, 0, "signed negation overflow is not folded");
    check_fold_case(binary(INT64_MAX, 1, BINARY_ADD), VNT_IR_BINARY, 0,
                    "integer overflow is not folded");
    check_fold_case(binary(1, 0, BINARY_DIVIDE), VNT_IR_BINARY, 0,
                    "integer division by zero is not folded");
    check_fold_case(binary(INT64_MIN, -1, BINARY_DIVIDE), VNT_IR_BINARY, 0,
                    "signed division overflow is not folded");
    check_fold_case(ast_create_binary(ast_create_float(1.0), ast_create_float(0.0),
                                      BINARY_DIVIDE),
                    VNT_IR_BINARY, 0, "floating division by zero is not folded");
    check_fold_case(ast_create_binary(ast_create_float(DBL_MAX), ast_create_float(DBL_MAX),
                                      BINARY_MULTIPLY),
                    VNT_IR_BINARY, 0, "non-finite floating result is not folded");
    check_rejects_missing_text_payload();
    check_constant_propagation();
    check_branch_fact_intersection();
    check_copy_propagation();
    check_copy_propagation_through_assignment();
    check_call_invalidates_constants_before_later_operands();
    check_rejects_disconnected_cycle();
    check_cfg_control_flow();
    check_cfg_constant_branch_pruning();
    check_cfg_prunes_unreachable_statements();
    check_cfg_definite_assignment();
    check_cfg_uninitialized_declaration();
    check_cfg_initialized_global_reads();
    check_cfg_liveness();

    if (failures) {
        fprintf(stderr, "%d HIR invariant test(s) failed.\n", failures);
        return 1;
    }
    puts("HIR invariants: PASS");
    return 0;
}
