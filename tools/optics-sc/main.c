/*
 * tools/optics-sc/main.c — the shader toolchain driver (ADR-0197).
 *
 * `optics-sc` is the only place `slangc` is invoked. A caller names a source, a
 * stage and an output; the tool supplies the compiler flags, reflects the
 * result, validates it against the installed contract, and emits language-native
 * artifacts. Nothing about the command line is the caller's to get wrong.
 *
 *   optics-sc build  --slangc P --source S --stage compute --entry main
 *                    --contract optics_gfx_abi.h
 *                    --out-spv out.spv --out-c out.shader.h
 *                    [--out-rs out.rs] [--out-json out.shader.json]
 *                    [--define D]... [--include DIR]... [--debug] [--name STEM]
 *   optics-sc check  --contract optics_gfx_abi.h --spv out.spv [--json out.shader.json]
 *   optics-sc version
 *   optics-sc meson-fragment
 */

#include "artifact.h"
#include "contract.h"
#include "emit.h"
#include "json.h"
#include "proc.h"
#include "reflect.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#define OPTICS_SC_VERSION "0.1.0"
#define OPTICS_SC_MAX_INCLUDES 32
#define OPTICS_SC_MAX_DEFINES 32

static const char *const SLANG_FIXED_FLAGS[] = {
    /* The whole point of the driver: nobody types these. */
    "-target",
    "spirv",
    "-profile",
    "spirv_1_6",
    /* Slang warns about the vk::binding spelling our contract uses. */
    "-Wno-41012",
};

static void usage(FILE *out) {
    fprintf(out,
            "optics-sc %s — the optics-gfx shader toolchain driver (ADR-0197)\n"
            "\n"
            "usage:\n"
            "  optics-sc build --slangc PATH --source FILE --stage {vertex|fragment|compute}\n"
            "                  --contract FILE --out-spv FILE --out-c FILE\n"
            "                  [--out-rs FILE] [--out-json FILE] [--entry NAME]\n"
            "                  [--define D]... [--include DIR]... [--debug] [--name STEM]\n"
            "                  [--no-push-struct] [--spirv-val PATH]\n"
            "  optics-sc check --contract FILE --spv FILE [--json FILE]\n"
            "                  [--spirv-val PATH]\n"
            "  optics-sc version\n"
            "  optics-sc meson-fragment\n",
            OPTICS_SC_VERSION);
}

static const char *base_name(const char *path) {
    const char *slash = strrchr(path, '/');
#ifdef _WIN32
    const char *back = strrchr(path, '\\');
    if (!slash || (back && back > slash))
        slash = back;
#endif
    return slash ? slash + 1 : path;
}

static void dir_name(const char *path, char *out, size_t out_size) {
    const char *base = base_name(path);
    size_t length = (size_t)(base - path);
    if (length == 0 || length >= out_size) {
        (void)snprintf(out, out_size, "%s", ".");
        return;
    }
    memcpy(out, path, length);
    out[length] = '\0';
}

/* "custom_effect.comp.slang" -> "custom_effect.comp" */
static void source_stem(const char *path, char *out, size_t out_size) {
    const char *base = base_name(path);
    size_t length = strlen(base);
    const char *suffix = strstr(base, ".slang");
    if (suffix)
        length = (size_t)(suffix - base);
    if (length >= out_size)
        length = out_size - 1;
    memcpy(out, base, length);
    out[length] = '\0';
}

static bool read_text(const char *path, char **out, size_t *out_size, char *error,
                      size_t error_size) {
    FILE *file = fopen(path, "rb");
    if (!file) {
        (void)snprintf(error, error_size, "cannot open %s", path);
        return false;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        (void)snprintf(error, error_size, "cannot size %s", path);
        return false;
    }
    long size = ftell(file);
    if (size < 0) {
        fclose(file);
        (void)snprintf(error, error_size, "cannot size %s", path);
        return false;
    }
    rewind(file);
    char *buffer = malloc((size_t)size + 1);
    if (!buffer) {
        fclose(file);
        (void)snprintf(error, error_size, "out of memory reading %s", path);
        return false;
    }
    size_t got = fread(buffer, 1, (size_t)size, file);
    fclose(file);
    buffer[got] = '\0';
    *out = buffer;
    *out_size = got;
    return true;
}

static int run_checked(const char *const argv[], const char *what, char *error, size_t error_size) {
    char tail[2048];
    int status = optics_sc_proc_run((char *const *)argv, tail, sizeof tail, error, error_size);
    if (status == 0)
        return 0;
    if (status < 0) {
        fprintf(stderr, "optics-sc: error: %s\n", error);
        return 1;
    }
    fprintf(stderr, "optics-sc: error: %s failed (exit %d)\n", what, status);
    if (tail[0]) {
        /* Re-indent the tool's own message so a build log shows one block. */
        for (const char *line = tail; *line;) {
            const char *newline = strchr(line, '\n');
            size_t length = newline ? (size_t)(newline - line) : strlen(line);
            fprintf(stderr, "  %.*s\n", (int)length, line);
            line = newline ? newline + 1 : line + length;
        }
    }
    return 1;
}

static bool spirv_val(const char *spirv_val_path, const char *spv, char *error, size_t error_size) {
    char *argv[] = {(char *)spirv_val_path, "--target-env", "vulkan1.3", (char *)spv, nullptr};
    char tail[1024];
    char run_error[256];
    int status = optics_sc_proc_run(argv, tail, sizeof tail, run_error, sizeof run_error);
    if (status == 0)
        return true;
    if (status < 0) {
        (void)snprintf(error, error_size, "could not run spirv-val: %s", run_error);
        return false;
    }
    char *newline = strchr(tail, '\n');
    if (newline)
        *newline = '\0';
    (void)snprintf(error, error_size, "spirv-val rejected the module: %.400s", tail);
    return false;
}

static int command_build(int argc, char **argv) {
    const char *slangc = nullptr;
    const char *spirv_val_path = "spirv-val";
    const char *source = nullptr;
    const char *stage_text = nullptr;
    const char *contract_path = nullptr;
    const char *out_spv = nullptr;
    const char *out_c = nullptr;
    const char *out_rs = nullptr;
    const char *out_json = nullptr;
    const char *entry = "main";
    const char *name_override = nullptr;
    const char *includes[OPTICS_SC_MAX_INCLUDES];
    const char *defines[OPTICS_SC_MAX_DEFINES];
    uint32_t include_count = 0;
    uint32_t define_count = 0;
    bool debug = false;
    bool push_struct = true;

    for (int i = 0; i < argc; ++i) {
        const char *arg = argv[i];
        const char *value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (strcmp(arg, "--slangc") == 0 && value) {
            slangc = value;
            i++;
        } else if (strcmp(arg, "--source") == 0 && value) {
            source = value;
            i++;
        } else if (strcmp(arg, "--stage") == 0 && value) {
            stage_text = value;
            i++;
        } else if (strcmp(arg, "--contract") == 0 && value) {
            contract_path = value;
            i++;
        } else if (strcmp(arg, "--out-spv") == 0 && value) {
            out_spv = value;
            i++;
        } else if (strcmp(arg, "--out-c") == 0 && value) {
            out_c = value;
            i++;
        } else if (strcmp(arg, "--out-rs") == 0 && value) {
            out_rs = value;
            i++;
        } else if (strcmp(arg, "--out-json") == 0 && value) {
            out_json = value;
            i++;
        } else if (strcmp(arg, "--entry") == 0 && value) {
            entry = value;
            i++;
        } else if (strcmp(arg, "--name") == 0 && value) {
            name_override = value;
            i++;
        } else if (strcmp(arg, "--include") == 0 && value) {
            if (include_count == OPTICS_SC_MAX_INCLUDES) {
                fprintf(stderr, "optics-sc: error: too many --include arguments\n");
                return 2;
            }
            includes[include_count++] = value;
            i++;
        } else if (strcmp(arg, "--define") == 0 && value) {
            if (define_count == OPTICS_SC_MAX_DEFINES) {
                fprintf(stderr, "optics-sc: error: too many --define arguments\n");
                return 2;
            }
            defines[define_count++] = value;
            i++;
        } else if (strcmp(arg, "--spirv-val") == 0 && value) {
            spirv_val_path = value;
            i++;
        } else if (strcmp(arg, "--debug") == 0) {
            debug = true;
        } else if (strcmp(arg, "--no-push-struct") == 0) {
            push_struct = false;
        } else if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "optics-sc: error: unrecognised argument '%s'\n", arg);
            return 2;
        }
    }

    if (!slangc || !source || !stage_text || !contract_path || !out_spv) {
        fprintf(stderr, "optics-sc: error: build needs --slangc, --source, --stage, --contract "
                        "and --out-spv\n");
        return 2;
    }

    char error[512];
    optics_sc_contract contract = {};
    if (!optics_sc_contract_load(&contract, contract_path, error, sizeof error)) {
        fprintf(stderr, "optics-sc: error: %s\n", error);
        return 1;
    }

    optics_sc_stage stage = OPTICS_SC_STAGE_COMPUTE;
    if (!optics_sc_stage_parse(stage_text, &stage)) {
        fprintf(stderr, "optics-sc: error: unknown stage '%s' (vertex, fragment, compute)\n",
                stage_text);
        return 2;
    }

    optics_sc_artifact artifact = {};
    char stem[OPTICS_SC_NAME_MAX];
    if (name_override)
        (void)snprintf(stem, sizeof stem, "%s", name_override);
    else
        source_stem(source, stem, sizeof stem);
    optics_sc_artifact_set_name(&artifact, stem);
    (void)snprintf(artifact.source, sizeof artifact.source, "%s", source);
    artifact.stage = stage;
    artifact.want_push_struct = push_struct;

    /* ---- compile ---------------------------------------------------- */
    char contract_dir[512];
    dir_name(contract_path, contract_dir, sizeof contract_dir);
    char reflection_path[1024];
    (void)snprintf(reflection_path, sizeof reflection_path, "%s.reflect.json", out_spv);

    char include_flags[OPTICS_SC_MAX_INCLUDES + 1][1024];
    char define_flags[OPTICS_SC_MAX_DEFINES][1024];
    const char *slang_argv[32 + OPTICS_SC_MAX_INCLUDES + OPTICS_SC_MAX_DEFINES];
    uint32_t n = 0;
    slang_argv[n++] = (char *)slangc;
    for (size_t i = 0; i < sizeof SLANG_FIXED_FLAGS / sizeof SLANG_FIXED_FLAGS[0]; ++i)
        slang_argv[n++] = (char *)SLANG_FIXED_FLAGS[i];
    if (debug) {
        /* Source lines and no optimisation: a captured frame is debuggable.
         * Slang spells the level `-O0` (not DXC's `-Od`). */
        slang_argv[n++] = "-g";
        slang_argv[n++] = "-O0";
    }
    (void)snprintf(include_flags[0], sizeof include_flags[0], "-I%s", contract_dir);
    slang_argv[n++] = include_flags[0];
    for (uint32_t i = 0; i < include_count; ++i) {
        (void)snprintf(include_flags[i + 1], sizeof include_flags[i + 1], "-I%s", includes[i]);
        slang_argv[n++] = include_flags[i + 1];
    }
    for (uint32_t i = 0; i < define_count; ++i) {
        (void)snprintf(define_flags[i], sizeof define_flags[i], "-D%s", defines[i]);
        slang_argv[n++] = define_flags[i];
    }
    slang_argv[n++] = "-entry";
    slang_argv[n++] = (char *)entry;
    slang_argv[n++] = "-stage";
    slang_argv[n++] = (char *)stage_text;
    slang_argv[n++] = "-reflection-json";
    slang_argv[n++] = reflection_path;
    slang_argv[n++] = (char *)source;
    slang_argv[n++] = "-o";
    slang_argv[n++] = (char *)out_spv;
    slang_argv[n] = nullptr;

    int status = run_checked(slang_argv, "slangc", error, sizeof error);
    if (status != 0)
        return status;

    /* ---- validate the bytes ----------------------------------------- */
    if (!spirv_val(spirv_val_path, out_spv, error, sizeof error)) {
        fprintf(stderr, "optics-sc: error: %s\n", error);
        remove(reflection_path);
        return 1;
    }

    /* ---- reflect and emit ------------------------------------------- */
    char *text = nullptr;
    size_t text_size = 0;
    if (!read_text(reflection_path, &text, &text_size, error, sizeof error)) {
        fprintf(stderr, "optics-sc: error: %s\n", error);
        return 1;
    }
    optics_sc_json_doc doc = {};
    if (!optics_sc_json_parse(&doc, text, text_size, error, sizeof error)) {
        fprintf(stderr, "optics-sc: error: %s: %s\n", reflection_path, error);
        free(text);
        return 1;
    }
    free(text);

    bool ok = optics_sc_read_spirv(&artifact, out_spv, error, sizeof error) &&
              optics_sc_reflect(&artifact, &doc, &contract, stage, error, sizeof error);
    optics_sc_json_free(&doc);
    remove(reflection_path);
    if (!ok) {
        fprintf(stderr, "optics-sc: error: %s: %s\n", source, error);
        optics_sc_artifact_release(&artifact);
        return 1;
    }

    /* The header #embeds the .spv by its base name, so the two must be siblings. */
    if (out_c) {
        char spv_dir[512];
        dir_name(out_spv, spv_dir, sizeof spv_dir);
        char c_dir[512];
        dir_name(out_c, c_dir, sizeof c_dir);
        if (strcmp(spv_dir, c_dir) != 0) {
            fprintf(stderr,
                    "optics-sc: error: --out-c (%s) must be in the same directory as "
                    "--out-spv (%s); the generated header embeds the bytecode by relative "
                    "name\n",
                    c_dir, spv_dir);
            optics_sc_artifact_release(&artifact);
            return 1;
        }
    }

    if ((out_c && !optics_sc_emit_c(&artifact, out_c, error, sizeof error)) ||
        (out_rs && !optics_sc_emit_rust(&artifact, out_rs, error, sizeof error)) ||
        (out_json && !optics_sc_emit_json(&artifact, out_json, error, sizeof error))) {
        fprintf(stderr, "optics-sc: error: %s\n", error);
        optics_sc_artifact_release(&artifact);
        return 1;
    }

    optics_sc_artifact_release(&artifact);
    return 0;
}

static bool sidecar_varyings_valid(const optics_sc_json_doc *doc, const char *key, bool allowed,
                                   const char *stage_name, char *error, size_t error_size) {
    uint32_t array = optics_sc_json_path(doc, 0, key);
    uint32_t count = 0;
    while (array != UINT32_MAX) {
        uint32_t item = optics_sc_json_array_at(doc, array, count);
        if (item == UINT32_MAX)
            break;
        if (count >= OPTICS_SC_MAX_VERTEX_INPUTS) {
            (void)snprintf(error, error_size, "artifact declares more than %u %s",
                           (uint32_t)OPTICS_SC_MAX_VERTEX_INPUTS, key);
            return false;
        }
        uint32_t components = 0;
        if (!optics_sc_json_uint_at(doc, item, "components", &components) || components < 1u ||
            components > 4u) {
            (void)snprintf(error, error_size, "artifact %s entry %u has %u components", key, count,
                           components);
            return false;
        }
        char scalar[16] = "";
        if (!optics_sc_json_string_at(doc, item, "scalar", scalar, sizeof scalar) ||
            (strcmp(scalar, "float32") != 0 && strcmp(scalar, "int32") != 0 &&
             strcmp(scalar, "uint32") != 0)) {
            (void)snprintf(error, error_size, "artifact %s entry %u has scalar '%s'", key, count,
                           scalar);
            return false;
        }
        count++;
    }
    if (!allowed && count != 0) {
        (void)snprintf(error, error_size, "artifact declares %s on a %s stage", key, stage_name);
        return false;
    }
    return true;
}

static int command_check(int argc, char **argv) {
    const char *contract_path = nullptr;
    const char *spv = nullptr;
    const char *json_path = nullptr;
    const char *spirv_val_path = "spirv-val";

    for (int i = 0; i < argc; ++i) {
        const char *arg = argv[i];
        const char *value = i + 1 < argc ? argv[i + 1] : nullptr;
        if (strcmp(arg, "--contract") == 0 && value) {
            contract_path = value;
            i++;
        } else if (strcmp(arg, "--spv") == 0 && value) {
            spv = value;
            i++;
        } else if (strcmp(arg, "--json") == 0 && value) {
            json_path = value;
            i++;
        } else if (strcmp(arg, "--spirv-val") == 0 && value) {
            spirv_val_path = value;
            i++;
        } else if (strcmp(arg, "--help") == 0 || strcmp(arg, "-h") == 0) {
            usage(stdout);
            return 0;
        } else {
            fprintf(stderr, "optics-sc: error: unrecognised argument '%s'\n", arg);
            return 2;
        }
    }
    if (!contract_path || !spv) {
        fprintf(stderr, "optics-sc: error: check needs --contract and --spv\n");
        return 2;
    }

    char error[512];
    optics_sc_contract contract = {};
    if (!optics_sc_contract_load(&contract, contract_path, error, sizeof error)) {
        fprintf(stderr, "optics-sc: error: %s\n", error);
        return 1;
    }

    optics_sc_artifact artifact = {};
    optics_sc_artifact_set_name(&artifact, base_name(spv));
    if (!optics_sc_read_spirv(&artifact, spv, error, sizeof error)) {
        fprintf(stderr, "optics-sc: error: %s\n", error);
        return 1;
    }
    if (!spirv_val(spirv_val_path, spv, error, sizeof error)) {
        fprintf(stderr, "optics-sc: error: %s\n", error);
        optics_sc_artifact_release(&artifact);
        return 1;
    }

    if (json_path) {
        char *text = nullptr;
        size_t text_size = 0;
        if (!read_text(json_path, &text, &text_size, error, sizeof error)) {
            fprintf(stderr, "optics-sc: error: %s\n", error);
            optics_sc_artifact_release(&artifact);
            return 1;
        }
        optics_sc_json_doc doc = {};
        if (!optics_sc_json_parse(&doc, text, text_size, error, sizeof error)) {
            fprintf(stderr, "optics-sc: error: %s: %s\n", json_path, error);
            free(text);
            optics_sc_artifact_release(&artifact);
            return 1;
        }
        free(text);

        char stage_text[32] = "compute";
        (void)optics_sc_json_string_at(&doc, 0, "stage", stage_text, sizeof stage_text);
        optics_sc_stage stage = OPTICS_SC_STAGE_COMPUTE;
        (void)optics_sc_stage_parse(stage_text, &stage);

        /* A sidecar from an older run carries the reflected facts, not the
         * source; reflect() re-checks them against *this* contract, which is
         * how a shipped artifact is proven to still match an installed tree. */
        bool ok = false;
        if (optics_sc_json_path(&doc, 0, "entries") == UINT32_MAX) {
            /* The sidecar is not a slangc reflection document: validate the
             * facts it does carry. */
            uint32_t abi = 0, push = 0;
            (void)optics_sc_json_uint_at(&doc, 0, "contract_abi", &abi);
            (void)optics_sc_json_uint_at(&doc, 0, "push_bytes", &push);
            if (abi != contract.abi) {
                (void)snprintf(error, sizeof error,
                               "artifact was built against shader contract %u, installed "
                               "contract is %u",
                               abi, contract.abi);
            } else if (push > contract.push_constant_bytes) {
                (void)snprintf(error, sizeof error,
                               "artifact declares %u push-constant bytes, contract guarantees %u",
                               push, contract.push_constant_bytes);
            } else {
                uint32_t color_outputs = 0;
                (void)optics_sc_json_uint_at(&doc, 0, "color_output_count", &color_outputs);
                uint32_t inputs = optics_sc_json_path(&doc, 0, "vertex_inputs");
                uint32_t input_count = 0;
                bool valid = color_outputs <= 1u;
                while (valid && inputs != UINT32_MAX) {
                    uint32_t input = optics_sc_json_array_at(&doc, inputs, input_count);
                    if (input == UINT32_MAX)
                        break;
                    if (input_count >= OPTICS_SC_MAX_VERTEX_INPUTS) {
                        (void)snprintf(error, sizeof error,
                                       "artifact declares more than %u vertex inputs",
                                       (uint32_t)OPTICS_SC_MAX_VERTEX_INPUTS);
                        valid = false;
                        break;
                    }
                    char format[40] = "";
                    if (!optics_sc_json_string_at(&doc, input, "format", format, sizeof format) ||
                        (strcmp(format, "OPTICS_GFX_FORMAT_R32_SFLOAT") != 0 &&
                         strcmp(format, "OPTICS_GFX_FORMAT_RG32_SFLOAT") != 0 &&
                         strcmp(format, "OPTICS_GFX_FORMAT_RGB32_SFLOAT") != 0 &&
                         strcmp(format, "OPTICS_GFX_FORMAT_RGBA32_SFLOAT") != 0)) {
                        (void)snprintf(error, sizeof error,
                                       "artifact vertex input %u has format '%s', which gfx "
                                       "cannot bind",
                                       input_count, format);
                        valid = false;
                        break;
                    }
                    input_count++;
                }
                if (valid && stage != OPTICS_SC_STAGE_VERTEX && input_count != 0) {
                    (void)snprintf(error, sizeof error,
                                   "artifact declares vertex inputs on a %s stage",
                                   optics_sc_stage_name(stage));
                    valid = false;
                }
                if (valid &&
                    !sidecar_varyings_valid(&doc, "vertex_outputs", stage == OPTICS_SC_STAGE_VERTEX,
                                            optics_sc_stage_name(stage), error, sizeof error))
                    valid = false;
                if (valid && !sidecar_varyings_valid(
                                 &doc, "fragment_inputs", stage == OPTICS_SC_STAGE_FRAGMENT,
                                 optics_sc_stage_name(stage), error, sizeof error))
                    valid = false;
                if (valid && stage != OPTICS_SC_STAGE_FRAGMENT && color_outputs != 0) {
                    (void)snprintf(error, sizeof error,
                                   "artifact declares a colour output on a %s stage",
                                   optics_sc_stage_name(stage));
                    valid = false;
                }
                ok = valid;
            }
        } else {
            ok = optics_sc_reflect(&artifact, &doc, &contract, stage, error, sizeof error);
        }
        optics_sc_json_free(&doc);
        if (!ok) {
            fprintf(stderr, "optics-sc: error: %s: %s\n", json_path, error);
            optics_sc_artifact_release(&artifact);
            return 1;
        }
    }

    printf("%s: ok (%u SPIR-V words, contract %u)\n", spv, artifact.spirv_words, contract.abi);
    optics_sc_artifact_release(&artifact);
    return 0;
}

static int command_meson_fragment(void) {
    /* Printed, not imported: Meson only resolves `import()` against its own
     * module directory, so a project cannot publish a module (ADR-0197,
     * negative knowledge 3). The fragment is generated from the same flag set
     * the tool itself uses, so it cannot drift. */
    printf("# Generated by `optics-sc meson-fragment` (ADR-0197). Paste into a\n"
           "# meson.build; the flags are optics-sc's, not yours.\n"
           "optics_sc = find_program('optics-sc', native : true)\n"
           "slangc    = find_program('slangc')          # build machine only\n"
           "spirv_val = find_program('spirv-val')       # build machine only\n"
           "shader_inc = run_command('pkg-config', '--variable=shaderdir', 'optics-gfx-shaders',\n"
           "                         check : true).stdout().strip()\n"
           "shader_abi = run_command('pkg-config', '--variable=shader_abi', "
           "'optics-gfx-shaders',\n"
           "                         check : true).stdout().strip()\n"
           "contract   = shader_inc / 'optics_gfx_abi.h'\n"
           "\n"
           "custom_target('my_effect',\n"
           "  input        : 'shaders/my_effect.comp.slang',\n"
           "  output       : ['my_effect.comp.spv', 'my_effect.comp.shader.h'],\n"
           "  depend_files : contract,\n"
           "  command      : [optics_sc, 'build',\n"
           "                  '--slangc', slangc, '--spirv-val', spirv_val,\n"
           "                  '--source', '@INPUT@', '--stage', 'compute', '--entry', 'main',\n"
           "                  '--contract', contract,\n"
           "                  '--out-spv', '@OUTPUT0@', '--out-c', '@OUTPUT1@',\n"
           "                  '--include', shader_inc],\n"
           ")\n"
           "# Then, in your C source:\n"
           "#   #include \"my_effect.comp.shader.h\"\n"
           "# and size the pipeline from MY_EFFECT_COMP_PUSH_BYTES /\n"
           "# MY_EFFECT_COMP_SPV_WORDS instead of re-typing either.\n");
    return 0;
}

int main(int argc, char **argv) {
    if (argc < 2) {
        usage(stderr);
        return 2;
    }
    const char *command = argv[1];
    if (strcmp(command, "version") == 0 || strcmp(command, "--version") == 0) {
        printf("optics-sc %s\n", OPTICS_SC_VERSION);
        return 0;
    }
    if (strcmp(command, "build") == 0)
        return command_build(argc - 2, argv + 2);
    if (strcmp(command, "check") == 0)
        return command_check(argc - 2, argv + 2);
    if (strcmp(command, "meson-fragment") == 0)
        return command_meson_fragment();
    if (strcmp(command, "--help") == 0 || strcmp(command, "-h") == 0 ||
        strcmp(command, "help") == 0) {
        usage(stdout);
        return 0;
    }
    fprintf(stderr, "optics-sc: error: unknown command '%s'\n", command);
    usage(stderr);
    return 2;
}
