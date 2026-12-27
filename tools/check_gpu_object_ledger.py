#!/usr/bin/env python3
"""Check Vulkan ownership classification and observation ledger calls (ADR-0129).

For each tracked object, require a matching creation helper in the caller,
restrict destruction to its designated helper, and verify both ledger calls.
Check temporary lifetimes within a function and kind names against observe.h.
These source checks complement the runtime drain tests.
"""

from __future__ import annotations

import re
import sys
from pathlib import Path

from c_source import function_spans, strip_comments

ROOT = Path(__file__).resolve().parent.parent
CHOKEPOINT = ROOT / "libs" / "gfx" / "src" / "vulkan" / "objects.c"

# Helper stem -> ledger row, destroy call, creation calls. Fences and
# semaphores share a drain assertion. A command pool owns its buffers.
OBJECTS = {
    "pipeline": ("vk_pipeline", "vkDestroyPipeline", ("vkCreateGraphicsPipelines", "vkCreateComputePipelines")),
    "layout": ("vk_layout", "vkDestroyPipelineLayout", ("vkCreatePipelineLayout",)),
    "cmd": ("vk_cmd", "vkDestroyCommandPool", ("vkCreateCommandPool",)),
    "fence": ("vk_fence", "vkDestroyFence", ("vkCreateFence",)),
    "semaphore": ("vk_fence", "vkDestroySemaphore", ("vkCreateSemaphore",)),
    "query": ("vk_query", "vkDestroyQueryPool", ("vkCreateQueryPool",)),
    "swapchain": ("vk_swapchain", "vkDestroySwapchainKHR", ("vkCreateSwapchainKHR",)),
}
CREATES = {call: f"optics_gfx_vk_{stem}_object_created"
           for stem, (_, _, calls) in OBJECTS.items() for call in calls}
DESTROYS = {call: f"optics_gfx_vk_{stem}_object_destroyed"
            for stem, (_, call, _) in OBJECTS.items()}

CLASSIFICATION: dict[str, tuple[str, str]] = {
    **{call: ("accounted", helper) for call, helper in (CREATES | DESTROYS).items()},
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
    "vkCreatePipelineCache": ("module_owned", "device-owned cache, destroyed at teardown"),
    "vkDestroyPipelineCache": ("module_owned", "device-owned cache"),
    # Pools own their buffers. Reset operations do not transfer ownership.
    "vkResetCommandPool": ("module_owned", "surface-owned pool"),
    "vkAllocateCommandBuffers": ("module_owned", "single buffer from the surface pool"),
    "vkFreeCommandBuffers": ("module_owned", "surface teardown"),
    "vkResetQueryPool": ("module_owned", "host-side reset of a pool the ledger already owns"),
    "vkResetFences": ("module_owned", "host-side reset of surface/queue-owned fences"),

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

OWNERSHIP_RE = re.compile(r"\b(vk(?:Create|Allocate|Destroy|Free|Reset)[A-Za-z0-9_]+)\b")

VOCABULARY = ROOT / "libs" / "gfx" / "include" / "optics" / "gfx" / "observe.h"
# A declared kind, from the closed list's own comment block:
#     *     "vk_memory"   gfx/core   VkDeviceMemory (slab or dedicated)
# A trailing "[unaccounted]" marks a kind that is declared and deliberately not yet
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


def enclosing_function(code: str, offset: int) -> tuple[str, str] | None:
    for name, start, end in function_spans(code):
        if start <= offset < end:
            return name, code[start:end]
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
            if not re.search(rf"\b{accountant}\s*\(", body):
                errors.append(
                    f"{label}: {symbol}() in {name}() creates a GPU object without calling "
                    f"{accountant}(). An object that skips the ledger is invisible to the drain "
                    f"report (ADR-0129)."
                )
    return errors


def check_destroy_placement(label: str, code: str, *, in_objects: bool = False) -> list[str]:
    errors = []
    for symbol, helper in DESTROYS.items():
        for match in re.finditer(rf"\b{symbol}\s*\(", code):
            where = enclosing_function(code, match.start()) if in_objects else None
            if not where or where[0] != helper:
                line = code.count("\n", 0, match.start()) + 1
                errors.append(f"{label}:{line}: {symbol}() only allowed in objects.c::{helper}()")
    return errors


def check_helpers(code: str, literals: str) -> list[str]:
    bodies = {name: (code[a:b], literals[a:b]) for name, a, b in function_spans(code)}
    errors = []
    for stem, (kind, destroy, _) in OBJECTS.items():
        for action, macro in (("created", "ACQUIRE"), ("destroyed", "RELEASE")):
            helper = f"optics_gfx_vk_{stem}_object_{action}"
            if helper not in bodies:
                errors.append(f"objects.c: missing {helper}()")
                continue
            body, strings = bodies[helper]
            if action == "destroyed" and not re.search(rf"\b{destroy}\s*\(", body):
                errors.append(f"objects.c: {helper} must call {destroy}()")
            call = rf"\bOPTICS_GFX_VK_OBJECT_{macro}\s*\("
            if not any(re.match(rf'[^,;]+,\s*"{kind}"\s*\)', strings[m.end():])
                       for m in re.finditer(call, body)):
                errors.append(f"objects.c: {helper} must {macro} the {kind} row")
    return errors


def check_classification(label: str, code: str) -> list[str]:
    """Classify ownership calls and verify function-local temporaries."""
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
        if cls == "temporary" and symbol.startswith(("vkCreate", "vkAllocate")):
            destroy = symbol.replace("vkCreate", "vkDestroy").replace("vkAllocate", "vkFree")
            where = enclosing_function(code, match.start())
            if where is None or not re.search(rf"\b{destroy}\s*\(", where[1]):
                errors.append(f"{label}: temporary {symbol}() requires {destroy}() in the same function")
    return errors


def vocabulary() -> tuple[set[str], set[str]]:
    """Kinds declared in observe.h, and the subset marked [unaccounted]."""
    try:
        raw = VOCABULARY.read_text(encoding="utf-8")
    except OSError as exc:
        raise SystemExit(f"gpu object ledger gate: {exc}") from exc
    declared = set(KIND_DECL_RE.findall(raw))
    reserved = set(KIND_UNACCOUNTED_RE.findall(raw))
    if not declared:
        raise SystemExit(f"{VOCABULARY.relative_to(ROOT)}: no kind declarations found")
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

    misplaced = code("void wrong(void) { vkDestroyPipeline(d, p, nullptr); }")
    if not check_destroy_placement("objects.c", misplaced, in_objects=True):
        failures.append("a destroy in the wrong function of objects.c was accepted")

    if failures:
        sys.stderr.write("gpu object ledger self-test failed:\n")
        for failure in failures:
            sys.stderr.write(f"  - {failure}\n")
        return 1
    print("gpu object ledger self-test ok")
    return 0


def main(argv: list[str]) -> int:
    if "--self-test" in argv:
        return self_test()

    errors: list[str] = []

    declared_kinds, unaccounted_kinds = vocabulary()
    used_kinds: set[str] = set()
    helper_errors = ["missing Vulkan objects.c"]
    for path in sorted((ROOT / "libs").rglob("*.c")):
        label = str(path.relative_to(ROOT))
        raw = path.read_text(encoding="utf-8")
        code = strip_comments(raw)
        literals = strip_comments(raw, keep_strings=True)
        errors += check_create_pairing(label, code)
        errors += check_classification(label, code)
        errors += check_kind_vocabulary(label, literals, declared_kinds)
        used_kinds.update(KIND_LITERAL_RE.findall(literals))
        errors += check_destroy_placement(label, code, in_objects=path == CHOKEPOINT)
        if path == CHOKEPOINT:
            helper_errors = check_helpers(code, literals)
    errors += helper_errors

    # A gfx-owned kind nobody records is rot: the vocabulary then describes a
    # ledger row that does not exist. Marking it `[unaccounted]` with a reason is
    # the honest way to carry that debt, and the marker is greppable.
    gfx_kinds = {k for k in declared_kinds if k.startswith("vk_") or k in GATE_OWNED_KINDS}
    for kind in sorted(gfx_kinds - used_kinds - unaccounted_kinds):
        errors.append(
            f"{VOCABULARY.relative_to(ROOT)}: kind {kind!r} is declared but no gfx code records "
            f"it. Account it, mark it [unaccounted] with a reason, or remove it."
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
