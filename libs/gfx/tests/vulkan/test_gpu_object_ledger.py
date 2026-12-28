"""Check Vulkan ownership classification and observation ledger calls (ADR-0129).

Restrict tracked Vulkan APIs to their typed factories and destructors in
objects.c, where a successful creation acquires its ledger row.
Check temporary lifetimes within a function and kind names against observe.h.
Runtime drain tests cover control flow and the handles actually released.
"""

from __future__ import annotations

import re
import sys
import unittest
from collections import Counter
from pathlib import Path

ROOT = Path(__file__).resolve().parents[4]
sys.path.insert(0, str(ROOT / "tools"))
from c_source import CALL_RE, function_spans, is_library_test, strip_comments

CHOKEPOINT = ROOT / "libs" / "gfx" / "src" / "vulkan" / "objects.c"

# Raw entry point -> sole private wrapper in objects.c, ledger row.
HELPERS = {
    "vkCreateGraphicsPipelines": ("create_graphics_pipeline", "vk_pipeline"),
    "vkCreateComputePipelines": ("create_compute_pipeline", "vk_pipeline"),
    "vkDestroyPipeline": ("pipeline_object_destroyed", "vk_pipeline"),
    "vkCreatePipelineLayout": ("create_pipeline_layout", "vk_layout"),
    "vkDestroyPipelineLayout": ("layout_object_destroyed", "vk_layout"),
    "vkCreateCommandPool": ("create_command_pool", "vk_cmd"),
    "vkDestroyCommandPool": ("cmd_object_destroyed", "vk_cmd"),
    "vkCreateFence": ("create_fence", "vk_fence"),
    "vkDestroyFence": ("fence_object_destroyed", "vk_fence"),
    "vkCreateSemaphore": ("create_semaphore", "vk_fence"),
    "vkDestroySemaphore": ("semaphore_object_destroyed", "vk_fence"),
    "vkCreateQueryPool": ("create_query_pool", "vk_query"),
    "vkDestroyQueryPool": ("query_object_destroyed", "vk_query"),
    "vkCreateSwapchainKHR": ("create_swapchain", "vk_swapchain"),
    "vkDestroySwapchainKHR": ("swapchain_object_destroyed", "vk_swapchain"),
}

CLASSIFICATION = {
    **{call: ("accounted", kind) for call, (_, kind) in HELPERS.items()},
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
    # Shader modules die before the next drain point (ADR-0130).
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
    "vkCreateAndroidSurfaceKHR": ("module_owned", "gfx/surface-owned native surface"),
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

OWNERSHIP_RE = re.compile(r"\bvk(?:Create|Allocate|Destroy|Free|Reset)\w+\b")

VOCABULARY = ROOT / "libs" / "gfx" / "include" / "optics" / "gfx" / "observe.h"
KIND_DECL_RE = re.compile(r'^[ \t]*\*[ \t]+"([a-z][a-z0-9_]*)"[ \t]+(\S.*)$', re.MULTILINE)
# Ignore unrelated text, window and UI literals, even in the shared vocabulary.
GFX_KIND = r"vk_[a-z0-9_]+|bindless|host"
KIND_LITERAL_RE = re.compile(rf'"({GFX_KIND})"')


def check_ownership(label: str, code: str, *, in_objects: bool = False) -> list[str]:
    """Raw tracked symbols are private to objects.c, including function references."""
    errors = []
    for match in OWNERSHIP_RE.finditer(code):
        symbol = match[0]
        line = code.count("\n", 0, match.start()) + 1
        if symbol not in CLASSIFICATION:
            errors.append(f"{label}:{line}: classify {symbol} in CLASSIFICATION with a reason")
            continue
        role, reason = CLASSIFICATION[symbol]
        if not reason.strip():
            errors.append(f"{label}:{line}: {symbol} classified {role!r} without a reason")
        if symbol in HELPERS and not in_objects:
            helper, _ = HELPERS[symbol]
            errors.append(f"{label}:{line}: {symbol} is private to objects.c, use optics_gfx_vk_{helper}()")
        elif role == "temporary" and symbol.startswith(("vkCreate", "vkAllocate")):
            destroy = symbol.replace("vkCreate", "vkDestroy").replace("vkAllocate", "vkFree")
            body = next((code[a:b] for _, a, b in function_spans(code) if a <= match.start() < b), "")
            if destroy not in CALL_RE.findall(body):
                errors.append(f"{label}:{line}: {symbol}() requires {destroy}() in the same function")
    return errors


def check_helpers(code: str, literals: str) -> list[str]:
    """Check each raw API has one call site, with the right ledger row."""
    bodies = {name: (code[a:b], literals[a:b]) for name, a, b in function_spans(code)}
    counts = Counter(OWNERSHIP_RE.findall(code))
    errors = []
    for symbol, (stem, kind) in HELPERS.items():
        helper = "optics_gfx_vk_" + stem
        body, strings = bodies.get(helper, ("", ""))
        if counts[symbol] != 1 or symbol not in CALL_RE.findall(body):
            errors.append(f"objects.c: {symbol} must occur exactly once, in {helper}()")
        action = "ACQUIRE" if symbol.startswith("vkCreate") else "RELEASE"
        calls = list(re.finditer(rf"\bOPTICS_GFX_VK_OBJECT_{action}\s*\(", body))
        if len(calls) != 1 or not re.match(rf'[^,;]+,\s*"{kind}"\s*\)', strings[calls[0].end():]):
            errors.append(f"objects.c: {helper} must {action} the {kind} row once")
    return errors


def vocabulary() -> tuple[set[str], set[str]]:
    """Kinds declared in observe.h, and the subset marked [unaccounted]."""
    rows = KIND_DECL_RE.findall(VOCABULARY.read_text(encoding="utf-8"))
    if not rows:
        raise ValueError(f"{VOCABULARY.relative_to(ROOT)}: no kind declarations found")
    return {kind for kind, _ in rows}, {kind for kind, desc in rows if "[unaccounted]" in desc}


def check_kind_vocabulary(label: str, literals: str, declared: set[str], used: set[str]) -> list[str]:
    errors = []
    for match in KIND_LITERAL_RE.finditer(literals):
        kind = match[1]
        used.add(kind)
        if kind not in declared:
            line = literals.count("\n", 0, match.start()) + 1
            errors.append(f"{label}:{line}: unknown kind {kind!r}, see "
                          f"{VOCABULARY.relative_to(ROOT)} (ADR-0129)")
    return errors


class GpuObjectLedger(unittest.TestCase):
    def test_ownership_examples(self):
        destroy = "vkDestroyPipeline(d, p, nullptr);"
        module = "vkCreateShaderModule(d, &ci, nullptr, &m);"
        cases = [
            ("vkCreateComputePipelines(d, cache, 1, &ci, nullptr, &p);", "create_compute_pipeline"),
            ("vkCreateGraphicsPipelines(d, cache, 1, &ci, nullptr, &p);", "create_graphics_pipeline"),
            ("vkCreateFence(d, &ci, nullptr, &f);", "create_fence"),
            ("create = &vkCreateFence;", "create_fence"),
            ("optics_gfx_vk_create_fence(d, &ci, &f);", ""),
            (destroy, "pipeline_object_destroyed"),
            (f"/* {destroy} */ optics_gfx_vk_pipeline_object_destroyed(d, p);", ""),
            ("vkCreateSamplerYcbcrConversion(d, &ci, nullptr, &c);", "classify"),
            (module, "vkDestroyShaderModule"),
            (module + "}\nvoid other(void) { vkDestroyShaderModule(d, m, nullptr);", "vkDestroyShaderModule"),
            (module + "vkDestroyShaderModule(d, m, nullptr);", ""),
            ('row("vk_layout_extra");', "unknown kind"),
            ('row("vk_pipeline_layout");', "unknown kind"),
            ('row("vk_layout");', ""),
        ]
        for body, expected in cases:
            raw = f"void make(void) {{ {body} }}"
            errors = check_ownership("t.c", strip_comments(raw))
            errors += check_kind_vocabulary("t.c", strip_comments(raw, keep_strings=True), {"vk_layout"}, set())
            with self.subTest(body=body):
                if expected:
                    self.assertIn(expected, "\n".join(errors))
                else:
                    self.assertFalse(errors)

        wrong = f"void wrong(void) {{ {destroy} }}"
        self.assertTrue(any("vkDestroyPipeline " in e for e in check_helpers(wrong, wrong)))

        for row, should_fail in [
            ('ACQUIRE(d, "vk_fence")', False),
            ('ACQUIRE(d, "vk_cmd")', True),
            ('RELEASE(d, "vk_fence")', True),
        ]:
            raw = ('VkResult optics_gfx_vk_create_fence(void) { vkCreateFence(d, info, nullptr, out); '
                   f'OPTICS_GFX_VK_OBJECT_{row}; }}')
            errors = check_helpers(strip_comments(raw), strip_comments(raw, keep_strings=True))
            with self.subTest(row=row):
                self.assertEqual(any("optics_gfx_vk_create_fence " in e for e in errors), should_fail)

    def test_library_sources(self):
        errors: list[str] = []

        declared_kinds, unaccounted_kinds = vocabulary()
        used_kinds: set[str] = set()
        helper_errors = ["missing Vulkan objects.c"]
        for path in sorted((ROOT / "libs").rglob("*")):
            if path.suffix not in {".c", ".h", ".m"} or is_library_test(path.relative_to(ROOT)):
                continue
            label = str(path.relative_to(ROOT))
            raw = path.read_text(encoding="utf-8")
            code = strip_comments(raw)
            literals = strip_comments(raw, keep_strings=True)
            errors += check_ownership(label, code, in_objects=path == CHOKEPOINT)
            errors += check_kind_vocabulary(label, literals, declared_kinds, used_kinds)
            if path == CHOKEPOINT:
                helper_errors = check_helpers(code, literals)
        errors += helper_errors

        gfx_kinds = {k for k in declared_kinds if re.fullmatch(GFX_KIND, k)}
        for kind in sorted(gfx_kinds - used_kinds - unaccounted_kinds):
            errors.append(
                f"{VOCABULARY.relative_to(ROOT)}: kind {kind!r} is declared but no gfx code records "
                f"it. Account it, mark it [unaccounted] with a reason, or remove it."
            )

        self.assertFalse(errors, "\n".join(errors))


if __name__ == "__main__":
    unittest.main()
