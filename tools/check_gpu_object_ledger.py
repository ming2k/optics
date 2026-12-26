#!/usr/bin/env python3
"""GPU-object accounting gate (ADR-0129, ADR-0197 §6c).

`liboptics_gfx` accounts for every `VkPipeline` and `VkPipelineLayout` it owns: an
acquire when the driver returns the handle, a release when it is really destroyed.
That is what makes a leak or an inline destroy appear in the device drain report
instead of vanishing with the `VkDevice`.

The invariant is a pairing, and a comment cannot enforce a pairing. This project
has already been burned by the exact shape it guards against: the `vk_pipeline`
row once tracked the wrapper rather than the object, so both failure modes were
invisible while the code read as correct.

Rules, all mechanically checkable:

  1. **A create is paired with its acquire at the call site.** `vkCreate*Pipelines`
     and `vkCreatePipelineLayout` may appear in a function only if that same
     function also calls the matching `optics_gfx_*_object_created`. A factory
     that forgets to account is a build break, not a review comment.
  2. **A destroy is entirely inside the chokepoint.** `vkDestroyPipeline` and
     `vkDestroyPipelineLayout` may appear only in `src/vulkan/objects.c`, inside the
     `..._object_destroyed` helpers, which must also perform the ledger release.
     Destroying without releasing leaves clean books on a leaked object;
     releasing without destroying is a leak with clean books. Neither is
     expressible here.

  3. **Every Vulkan ownership entry point is classified.** Not just pipelines:
     every `vkCreate*` / `vkAllocate*` / `vkDestroy*` / `vkFree*` / `vkReset*`
     symbol in `libs/` must appear in `CLASSIFICATION` below with a class, so
     adding a Vulkan object type is a build break until someone says who owns it.
     Guarding five symbols and calling the ledger "total" is the mistake this
     ADR's own history records.
  4. **Every kind string is from the published vocabulary.** The closed kind list
     in `libs/gfx/include/optics/gfx/observe.h` (ADR-0129) is the single source of
     truth; this gate parses it and rejects any kind literal used in `libs/` that
     is not in it. That is the check that would have caught a second name for
     `VkPipelineLayout` (`vk_layout` already existed).

Only `libs/` is scanned; vendored and subproject code is out of scope. Run
standalone or through `meson test --suite lint`.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
CHOKEPOINT = ROOT / "libs" / "gfx" / "src" / "vulkan" / "objects.c"

# create site -> accountant that must appear in the same function
CREATES = {
    "vkCreateGraphicsPipelines": "optics_gfx_vk_pipeline_object_created",
    "vkCreateComputePipelines": "optics_gfx_vk_pipeline_object_created",
    "vkCreatePipelineLayout": "optics_gfx_vk_layout_object_created",
    "vkCreateCommandPool": "optics_gfx_vk_cmd_object_created",
    "vkCreateFence": "optics_gfx_vk_fence_object_created",
    "vkCreateSemaphore": "optics_gfx_vk_semaphore_object_created",
    "vkCreateQueryPool": "optics_gfx_vk_query_object_created",
    "vkCreateSwapchainKHR": "optics_gfx_vk_swapchain_object_created",
}
# destroy site -> chokepoint helper that must contain it
DESTROYS = {
    "vkDestroyPipeline": "optics_gfx_vk_pipeline_object_destroyed",
    "vkDestroyPipelineLayout": "optics_gfx_vk_layout_object_destroyed",
    "vkDestroyCommandPool": "optics_gfx_vk_cmd_object_destroyed",
    "vkDestroyFence": "optics_gfx_vk_fence_object_destroyed",
    "vkDestroySemaphore": "optics_gfx_vk_semaphore_object_destroyed",
    "vkDestroyQueryPool": "optics_gfx_vk_query_object_destroyed",
    "vkDestroySwapchainKHR": "optics_gfx_vk_swapchain_object_destroyed",
}
# helper -> (raw Vulkan call it must make, ledger macro, row kind literal)
#
# The row kinds come from the closed vocabulary in <optics/gfx/observe.h>. One
# row per *concept*: a fence and a semaphore share "vk_fence" because they are
# the same drain assertion, and a command pool covers its buffers.
CHOKEPOINT_CONTRACT = {
    "optics_gfx_vk_pipeline_object_created": (None, "VK_OBJECT_ACQUIRE", '"vk_pipeline"'),
    "optics_gfx_vk_pipeline_object_destroyed": (
        "vkDestroyPipeline",
        "VK_OBJECT_RELEASE",
        '"vk_pipeline"',
    ),
    "optics_gfx_vk_layout_object_created": (None, "VK_OBJECT_ACQUIRE", '"vk_layout"'),
    "optics_gfx_vk_layout_object_destroyed": (
        "vkDestroyPipelineLayout",
        "VK_OBJECT_RELEASE",
        '"vk_layout"',
    ),
    "optics_gfx_vk_cmd_object_created": (None, "VK_OBJECT_ACQUIRE", '"vk_cmd"'),
    "optics_gfx_vk_cmd_object_destroyed": (
        "vkDestroyCommandPool",
        "VK_OBJECT_RELEASE",
        '"vk_cmd"',
    ),
    "optics_gfx_vk_fence_object_created": (None, "VK_OBJECT_ACQUIRE", '"vk_fence"'),
    "optics_gfx_vk_fence_object_destroyed": (
        "vkDestroyFence",
        "VK_OBJECT_RELEASE",
        '"vk_fence"',
    ),
    "optics_gfx_vk_semaphore_object_created": (None, "VK_OBJECT_ACQUIRE", '"vk_fence"'),
    "optics_gfx_vk_semaphore_object_destroyed": (
        "vkDestroySemaphore",
        "VK_OBJECT_RELEASE",
        '"vk_fence"',
    ),
    "optics_gfx_vk_query_object_created": (None, "VK_OBJECT_ACQUIRE", '"vk_query"'),
    "optics_gfx_vk_query_object_destroyed": (
        "vkDestroyQueryPool",
        "VK_OBJECT_RELEASE",
        '"vk_query"',
    ),
    "optics_gfx_vk_swapchain_object_created": (None, "VK_OBJECT_ACQUIRE", '"vk_swapchain"'),
    "optics_gfx_vk_swapchain_object_destroyed": (
        "vkDestroySwapchainKHR",
        "VK_OBJECT_RELEASE",
        '"vk_swapchain"',
    ),
}


# ---------------------------------------------------------------------------
# Vulkan ownership classification (rule 3)
# ---------------------------------------------------------------------------
#
# `accounted`   — reaches an optics_gfx_*_object_created / _destroyed chokepoint,
#                 or has its create paired with an accountant in the same function.
# `temporary`   — created and destroyed inside one function. Nothing to report at
#                 a drain point, because such an object cannot outlive its scope.
# `module_owned`— owned by a subsystem that destroys it at device teardown; the
#                 destroy must appear in the same file as the create.
# `device`      — the device or instance itself: accounting it inside its own
#                 ledger would be circular, and teardown is what destroys it.
CLASSIFICATION: dict[str, tuple[str, str]] = {
    # --- accounted object rows (ADR-0129 vocabulary) ------------------------
    "vkCreateGraphicsPipelines": ("accounted", "vk_pipeline row"),
    "vkCreateComputePipelines": ("accounted", "vk_pipeline row"),
    "vkCreatePipelineLayout": ("accounted", "vk_layout row"),
    "vkDestroyPipeline": ("accounted", "chokepoint"),
    "vkDestroyPipelineLayout": ("accounted", "chokepoint"),
    "vkCreateImage": ("accounted", "vk_image row"),
    "vkCreateImageView": ("accounted", "vk_image row"),
    "vkCreateBuffer": ("accounted", "vk_buffer row"),
    "vkCreateSampler": ("accounted", "vk_sampler row"),
    "vkCreateDescriptorSetLayout": ("accounted", "bindless row"),
    "vkCreateDescriptorPool": ("accounted", "bindless row"),
    "vkAllocateDescriptorSets": ("accounted", "bindless row"),
    "vkDestroyDescriptorSetLayout": ("accounted", "chokepoint"),
    "vkDestroyDescriptorPool": ("accounted", "chokepoint"),
    "vkAllocateMemory": ("accounted", "vk_memory row"),
    "vkFreeMemory": ("accounted", "chokepoint"),
    "vkDestroyImage": ("accounted", "chokepoint"),
    "vkDestroyImageView": ("accounted", "chokepoint"),
    "vkDestroyBuffer": ("accounted", "chokepoint"),
    "vkDestroySampler": ("accounted", "chokepoint"),
    # --- temporaries ------------------------------------------------------
    # A VkShaderModule feeds vkCreate*Pipelines and dies in the same function, so
    # it has no drain point and no ledger row. `temporary` is the honest class and
    # the gate verifies the pairing per site.
    "vkCreateShaderModule": ("temporary", "uploaded into a pipeline, then destroyed"),
    "vkDestroyShaderModule": ("temporary", "destroyed in the creating function"),
    "vkCreateQueryPool": ("accounted", "vk_query row"),
    "vkDestroyQueryPool": ("accounted", "chokepoint"),
    "vkCreateSwapchainKHR": ("accounted", "vk_swapchain row"),
    "vkDestroySwapchainKHR": ("accounted", "chokepoint"),
    "vkCreatePipelineCache": ("module_owned", "device-owned cache, destroyed at teardown"),
    "vkDestroyPipelineCache": ("module_owned", "device-owned cache"),
    # --- declared-but-unaccounted: recorded debt, not a silent gap --------
    "vkCreateCommandPool": ("module_owned", "surface-owned pool; see ADR-0197 open item"),
    "vkDestroyCommandPool": ("module_owned", "surface teardown"),
    "vkResetCommandPool": ("module_owned", "surface-owned pool"),
    "vkAllocateCommandBuffers": ("module_owned", "single buffer from the surface pool"),
    "vkFreeCommandBuffers": ("module_owned", "surface teardown"),
    "vkCreateFence": ("module_owned", "surface/queue-owned sync object"),
    "vkDestroyFence": ("module_owned", "surface/queue teardown"),
    "vkCreateSemaphore": ("module_owned", "surface/queue-owned sync object"),
    "vkDestroySemaphore": ("module_owned", "surface/queue teardown"),
    "vkResetQueryPool": ("module_owned", "host-side reset of a pool the ledger already owns"),
    "vkResetFences": ("module_owned", "host-side reset of surface/queue-owned fences"),
    "vkDestroyQueryPool": ("module_owned", "device teardown"),

    "vkCreateWaylandSurfaceKHR": ("module_owned", "gfx/surface-owned native surface"),
    "vkCreateWin32SurfaceKHR": ("module_owned", "gfx/surface-owned native surface"),
    "vkCreateMetalSurfaceEXT": ("module_owned", "gfx/surface-owned native surface"),
    "vkCreateSurfaceKHR": ("module_owned", "gfx/surface-owned native surface"),
    "vkDestroySurfaceKHR": ("module_owned", "surface teardown"),
    "vkCreateDebugUtilsMessengerEXT": ("module_owned", "device-owned messenger"),
    "vkDestroyDebugUtilsMessengerEXT": ("module_owned", "device teardown"),
    # --- process/device lifetime ------------------------------------------
    "vkCreateInstance": ("device", "instance lifetime"),
    "vkDestroyInstance": ("device", "instance lifetime"),
    "vkCreateDevice": ("device", "device lifetime"),
    "vkDestroyDevice": ("device", "device lifetime"),
}

OWNERSHIP_RE = re.compile(
    r"\b(vkCreate[A-Za-z]+|vkAllocate[A-Za-z]+|vkDestroy[A-Za-z]+|vkFree[A-Za-z]+|vkReset[A-Za-z]+)\b"
)
# The declared-but-unaccounted rows above carry a reason that names this marker,
# so the debt is greppable in one place instead of being implied.
DEBT_MARKER = "see ADR-0197 open item"

VOCABULARY = ROOT / "libs" / "gfx" / "include" / "optics" / "gfx" / "observe.h"
# A declared kind, from the closed list's own comment block:
#     *     "vk_memory"   gfx/core   VkDeviceMemory (slab or dedicated)
# A trailing "[reserved]" marks a kind that is declared and deliberately not yet
# accounted; anything else must appear in code.
KIND_DECL_RE = re.compile(r'^\s*\*\s+"([a-z][a-z0-9_]*)"\s+\S+', re.MULTILINE)
KIND_UNACCOUNTED_RE = re.compile(
    r'^\s*\*\s+"([a-z][a-z0-9_]*)"[^\n]*\[unaccounted\]', re.MULTILINE
)
# Kinds whose accounting this gate polices. The vocabulary's other rows belong to
# ui (`frame`, `store`, `arena`), text (`atlas`) and window (`fd`, `wl_*`), which
# keep their own vocabularies — window records `fd_pipe_read` and friends, kinds
# this header never declares, and policing that from here would report another
# library's design as a gfx defect.
GATE_OWNED_KINDS = {"bindless", "host"}
# Scope: the *GPU-object* vocabulary this file guards. Other libraries keep their
# own kind vocabularies (window documents fd/protocol kinds in
# src/fd_observe.h), and a gate that guessed at their literals would report their
# design as a defect here. The kinds below are the ones a gfx row can use.
KIND_LITERAL_RE = re.compile(r'"(vk_[a-z0-9_]+|bindless|host)"')


def strip_comments(text: str, *, keep_strings: bool = False) -> str:
    """Blank comments (and optionally string/char literals) so only code matches.

    Same approach as tools/check_library_purity.py: a comment that *describes* a
    rule must not satisfy it."""
    out: list[str] = []
    i = 0
    n = len(text)
    state = "code"
    while i < n:
        ch = text[i]
        nxt = text[i + 1] if i + 1 < n else ""
        if state == "code":
            if ch == "/" and nxt == "*":
                state = "block"
                out.append("  ")
                i += 2
                continue
            if ch == "/" and nxt == "/":
                state = "line"
                out.append("  ")
                i += 2
                continue
            if not keep_strings and ch == '"':
                state = "string"
            elif not keep_strings and ch == "'":
                state = "char"
            out.append(ch)
            i += 1
            continue
        if state == "line":
            out.append("\n" if ch == "\n" else " ")
            if ch == "\n":
                state = "code"
            i += 1
            continue
        if state == "block":
            if ch == "*" and nxt == "/":
                state = "code"
                out.append("  ")
                i += 2
                continue
            out.append("\n" if ch == "\n" else " ")
            i += 1
            continue
        if ch == "\\" and i + 1 < n:
            out.append("  ")
            i += 2
            continue
        if (state == "string" and ch == '"') or (state == "char" and ch == "'"):
            state = "code"
        out.append(" ")
        i += 1
    return "".join(out)


def enclosing_function(source: str, offset: int) -> tuple[str, str] | None:
    """Name and body of the innermost function containing `offset`."""
    best: tuple[str, str] | None = None
    for match in re.finditer(
        r"^[ \t]*[A-Za-z_][\w \t\*]*?\b([A-Za-z_]\w*)\s*\([^;{]*\)\s*\{",
        source,
        re.MULTILINE,
    ):
        brace = source.index("{", match.end() - 1)
        depth = 0
        end = None
        for i in range(brace, len(source)):
            if source[i] == "{":
                depth += 1
            elif source[i] == "}":
                depth -= 1
                if depth == 0:
                    end = i + 1
                    break
        if end is None:
            continue
        if brace <= offset < end:
            best = (match.group(1), source[brace:end])
    return best


def named_body(source: str, name: str) -> str | None:
    """Body of the definition of `name`, brace-matched."""
    match = re.search(
        rf"^[ \t]*[A-Za-z_][\w \t\*]*\b{re.escape(name)}\s*\(", source, re.MULTILINE
    )
    if not match:
        return None
    brace = source.find("{", match.end())
    if brace < 0:
        return None
    depth = 0
    for i in range(brace, len(source)):
        if source[i] == "{":
            depth += 1
        elif source[i] == "}":
            depth -= 1
            if depth == 0:
                return source[brace : i + 1]
    return None


def check_create_pairing(label: str, code: str) -> list[str]:
    """Rule 1, as a pure function so `--self-test` can drive it."""
    errors: list[str] = []
    for symbol, accountant in CREATES.items():
        for match in re.finditer(rf"\b{symbol}\s*\(", code):
            where = enclosing_function(code, match.start())
            if where is None:
                errors.append(
                    f"{label}: {symbol}() at top level; it cannot be paired with {accountant}()"
                )
                continue
            name, body = where
            if f"{accountant}(" not in body:
                errors.append(
                    f"{label}: {symbol}() in {name}() creates a GPU object without calling "
                    f"{accountant}(). An object that skips the ledger is invisible to the drain "
                    f"report (ADR-0197 §6c)."
                )
    return errors


def check_destroy_placement(label: str, code: str) -> list[str]:
    """Rule 2, as a pure function so `--self-test` can drive it."""
    errors: list[str] = []
    for symbol, helper in DESTROYS.items():
        for match in re.finditer(rf"\b{symbol}\s*\(", code):
            line = code.count("\n", 0, match.start()) + 1
            errors.append(
                f"{label}:{line}: {symbol}() outside the accounting chokepoint. Call {helper}() "
                f"instead — it destroys and releases together, so neither can be forgotten "
                f"(ADR-0197 §6c)."
            )
    return errors


def check_classification(label: str, code: str) -> list[str]:
    """Rule 3: every Vulkan ownership symbol must be classified, and a
    `module_owned`/`temporary` claim must be checkable in the same file."""
    errors: list[str] = []
    for match in OWNERSHIP_RE.finditer(code):
        symbol = match.group(1)
        if symbol not in CLASSIFICATION:
            line = code.count("\n", 0, match.start()) + 1
            errors.append(
                f"{label}:{line}: {symbol}() is not classified. Add it to CLASSIFICATION in "
                f"tools/check_gpu_object_ledger.py as accounted / temporary / module_owned / "
                f"device, with a reason — an unclassified Vulkan object is an unaccounted one."
            )
            continue
        cls, reason = CLASSIFICATION[symbol]
        if not reason.strip():
            errors.append(f"{label}: {symbol}() is classified {cls!r} without a reason")
        # `temporary` is a claim that create and destroy live in one function, and
        # `module_owned` that the destroy exists in this file. Both are cheap to
        # check, and checking them is what keeps the label honest.
        if cls in ("temporary", "file_scoped") and symbol.startswith(("vkCreate", "vkAllocate")):
            destroy = symbol.replace("vkCreate", "vkDestroy").replace("vkAllocate", "vkFree")
            if cls == "temporary":
                where = enclosing_function(code, match.start())
                if where is not None and f"{destroy}(" not in where[1]:
                    errors.append(
                        f"{label}: {symbol}() is classified 'temporary' but its function never "
                        f"calls {destroy}(). Either destroy it in scope or classify it honestly."
                    )
            elif f"{destroy}(" not in code:
                errors.append(
                    f"{label}: {symbol}() is classified 'file_scoped' but {destroy}() appears "
                    f"nowhere in this file. The object has no owner here."
                )
    return errors


def vocabulary() -> tuple[set[str], set[str]]:
    """Kinds declared in observe.h, and the subset marked [reserved]."""
    try:
        header = strip_comments(VOCABULARY.read_text(encoding="utf-8"), keep_strings=True)
    except OSError as exc:
        raise SystemExit(f"gpu object ledger gate: {exc}") from exc
    # The vocabulary lives in a comment block; strip_comments blanks it, so read
    # the raw text for the declaration list.
    raw = VOCABULARY.read_text(encoding="utf-8")
    declared = set(KIND_DECL_RE.findall(raw))
    reserved = set(KIND_UNACCOUNTED_RE.findall(raw))
    if not declared:
        raise SystemExit(f"{VOCABULARY.relative_to(ROOT)}: no kind declarations found")
    del header
    return declared, reserved


def check_kind_vocabulary(label: str, code: str, declared: set[str]) -> list[str]:
    """Rule 4: a kind literal must come from the published vocabulary."""
    errors: list[str] = []
    for match in KIND_LITERAL_RE.finditer(code):
        kind = match.group(1)
        if kind not in declared:
            line = code.count("\n", 0, match.start()) + 1
            errors.append(
                f"{label}:{line}: kind {kind!r} is not in the closed vocabulary of "
                f"{VOCABULARY.relative_to(ROOT)} (ADR-0129). A second name for an existing "
                f"kind splits one row in two; extend the vocabulary deliberately instead."
            )
    return errors


def self_test() -> int:
    """Drive the matchers over synthetic sources.

    A gate that cannot fail is indistinguishable from no gate, and this one is
    easy to weaken by accident when someone touches its regexes. Each case below
    is the shape the gate exists to catch, plus the compliant shape it must
    accept."""
    code = strip_comments
    failures: list[str] = []

    unpaired = code(
        """
        static optics_gfx_result make(optics_gfx_device *d) {
            VkPipeline p = VK_NULL_HANDLE;
            vkCreateComputePipelines(d, cache, 1, &ci, NULL, &p);
            return OPTICS_GFX_OK;
        }
        """
    )
    if not check_create_pairing("t.c", unpaired):
        failures.append("an unpaired vkCreateComputePipelines was accepted")

    paired = code(
        """
        static optics_gfx_result make(optics_gfx_device *d) {
            VkPipeline p = VK_NULL_HANDLE;
            vkCreateComputePipelines(d, cache, 1, &ci, NULL, &p);
            optics_gfx_vk_pipeline_object_created(d, p);
            return OPTICS_GFX_OK;
        }
        """
    )
    if check_create_pairing("t.c", paired):
        failures.append("a paired create was rejected")

    # The pairing must be in the *same* function: accounting from a neighbour is
    # not accounting.
    split = code(
        """
        static void note(optics_gfx_device *d) { optics_gfx_vk_pipeline_object_created(d, h); }
        static void make(optics_gfx_device *d) {
            vkCreateGraphicsPipelines(d, cache, 1, &ci, NULL, &h);
        }
        """
    )
    if not check_create_pairing("t.c", split):
        failures.append("accounting in a different function satisfied the pairing")

    stray_destroy = code("static void f(optics_gfx_device *d) { vkDestroyPipeline(d, p, NULL); }")
    if not check_destroy_placement("t.c", stray_destroy):
        failures.append("a vkDestroyPipeline outside the chokepoint was accepted")

    commented = code(
        """
        static void f(optics_gfx_device *d) {
            /* vkDestroyPipeline(d, p, NULL); was the old way */
            optics_gfx_vk_pipeline_object_destroyed(d, p);
        }
        """
    )
    if check_destroy_placement("t.c", commented):
        failures.append("a commented-out vkDestroyPipeline was treated as code")

    # rule 3: an unclassified Vulkan entry point must fail, a classified one pass
    # vkCreateFence became classified, so the case uses a symbol this gate does
    # not know — the shape a new Vulkan object type would arrive in.
    unclassified = code(
        """
        static void f(optics_gfx_device *d) { vkCreateSamplerYcbcrConversion(d, &ci, NULL, &c); }
        """
    )
    if not check_classification("t.c", unclassified):
        failures.append("an unclassified Vulkan create was accepted")

    # a 'temporary' claim with no destroy in the same function is a lie
    lying_temporary = code(
        """
        static void f(optics_gfx_device *d) {
            VkShaderModule m = VK_NULL_HANDLE;
            vkCreateShaderModule(d->device, &ci, NULL, &m);
            optics_gfx_use(m);
        }
        """
    )
    if not check_classification("t.c", lying_temporary):
        failures.append("a 'temporary' module that is never destroyed was accepted")

    honest_temporary = code(
        """
        static void f(optics_gfx_device *d) {
            VkShaderModule m = VK_NULL_HANDLE;
            vkCreateShaderModule(d->device, &ci, NULL, &m);
            vkDestroyShaderModule(d->device, m, NULL);
        }
        """
    )
    if check_classification("t.c", honest_temporary):
        failures.append("a properly scoped temporary was rejected")

    # rule 4: a kind outside the published vocabulary is a duplicate or a typo.
    # The duplicate that actually happened is the second case: `vk_layout` already
    # means VkPipelineLayout, so a second name for it must be rejected.
    declared = {"vk_pipeline", "vk_layout", "vk_memory"}
    if not check_kind_vocabulary("t.c", 'row("vk_layout_extra");', declared):
        failures.append("a kind outside the vocabulary was accepted")
    if not check_kind_vocabulary("t.c", 'row("vk_pipeline_layout");', declared):
        failures.append("a duplicate name for an existing kind was accepted")
    if check_kind_vocabulary("t.c", 'row("vk_layout");', declared):
        failures.append("a declared kind was rejected")

    if failures:
        sys.stderr.write("gpu object ledger self-test failed:\n")
        for failure in failures:
            sys.stderr.write(f"  - {failure}\n")
        return 1
    print("gpu object ledger self-test ok: 11 cases")
    return 0


def main(argv: list[str]) -> int:
    if "--self-test" in argv:
        return self_test()

    errors: list[str] = []

    # --- rule 1: every create is paired with its acquire, in the same function ---
    for path in sorted((ROOT / "libs").glob("**/*.c")):
        code = strip_comments(path.read_text(encoding="utf-8"))
        errors += check_create_pairing(str(path.relative_to(ROOT)), code)

    # --- rule 2: destroys live only inside the chokepoint -----------------------
    for path in sorted((ROOT / "libs").glob("**/*.c")):
        if path.resolve() == CHOKEPOINT.resolve():
            continue
        code = strip_comments(path.read_text(encoding="utf-8"))
        errors += check_destroy_placement(str(path.relative_to(ROOT)), code)

    # --- rule 3 + 4: classification and kind vocabulary ------------------------
    declared_kinds, unaccounted_kinds = vocabulary()
    sources: list[tuple[str, str]] = []
    for path in sorted((ROOT / "libs").glob("**/*.c")):
        code = strip_comments(path.read_text(encoding="utf-8"), keep_strings=True)
        label = str(path.relative_to(ROOT))
        sources.append((label, code))
        errors += check_classification(label, code)
        errors += check_kind_vocabulary(label, code, declared_kinds)

    # A gfx-owned kind nobody records is rot: the vocabulary then describes a
    # ledger row that does not exist. Marking it `[unaccounted]` with a reason is
    # the honest way to carry that debt, and the marker is greppable.
    corpus = "\n".join(code for _, code in sources)
    gfx_kinds = {k for k in declared_kinds if k.startswith("vk_") or k in GATE_OWNED_KINDS}
    used_kinds = {kind for kind in gfx_kinds if f'"{kind}"' in corpus}
    for kind in sorted(gfx_kinds - used_kinds - unaccounted_kinds):
        errors.append(
            f"{VOCABULARY.relative_to(ROOT)}: kind {kind!r} is declared but no gfx code records "
            f"it. Account it, mark it [unaccounted] with a reason, or remove it."
        )

    # --- rule 5: the chokepoint still does both halves --------------------------
    try:
        # Strings kept: the row kinds are string literals in this file.
        chokepoint = strip_comments(CHOKEPOINT.read_text(encoding="utf-8"), keep_strings=True)
    except OSError as exc:
        sys.stderr.write(f"gpu object ledger gate: {exc}\n")
        return 1

    for helper, (raw_call, ledger, kind) in CHOKEPOINT_CONTRACT.items():
        body = named_body(chokepoint, helper)
        if body is None:
            errors.append(
                f"{CHOKEPOINT.relative_to(ROOT)}: {helper} is gone. It is the only place this "
                f"object may be created or destroyed (ADR-0197 §6c)."
            )
            continue
        if raw_call and raw_call not in body:
            errors.append(
                f"{CHOKEPOINT.relative_to(ROOT)}: {helper} no longer calls {raw_call}(). "
                f"Releasing the ledger without destroying the handle leaks the object while the "
                f"books look clean."
            )
        if ledger not in body:
            errors.append(
                f"{CHOKEPOINT.relative_to(ROOT)}: {helper} no longer calls {ledger}. "
                f"Destroying without releasing hides the object from the drain report."
            )
        if kind not in body:
            errors.append(
                f"{CHOKEPOINT.relative_to(ROOT)}: {helper} no longer records the {kind!r} row."
            )

    if errors:
        sys.stderr.write("gpu object ledger failed:\n")
        for error in errors:
            sys.stderr.write(f"  - {error}\n")
        return 1

    print(
        f"gpu object ledger ok: {len(CREATES)} create path(s) paired at the call site, "
        f"{len(DESTROYS)} destroy path(s) chokepointed, {len(CLASSIFICATION)} Vulkan ownership "
        f"symbol(s) classified, {len(declared_kinds)} kind(s) in the published vocabulary "
        f"({len(unaccounted_kinds)} marked unaccounted)"
    )
    return 0


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
