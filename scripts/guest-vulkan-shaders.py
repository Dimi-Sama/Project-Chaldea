"""Bounded guest GLSL translation; every shader artifact stays in ignored build/.

This is a compiler front end, not a renderer compatibility claim. Pointer
translation accepts only scalar-packed target records whose std430 offsets can
be proved from the active declaration. Unknown pointer/cast/handle forms fail.
Original shader text is never embedded in this owned script or its tests.
"""
from __future__ import annotations

import os
import argparse
import copy
import hashlib
import json
import re
import struct
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
COMPILER = Path(os.environ.get("FGO_GLSLANG") or ROOT / "build/deps/glslang-16.6.0/bin/glslang.exe")
STAGES = {"vert": 0, "frag": 1, "comp": 2, "geom": 3, "tesc": 4, "tese": 5}
TEXTURE64_CONSUMER_LIMIT = 8
# Versioned full64 handle table (contract 1). A guest texture/sampler token is
# an opaque 64-bit value that reaches a shader through data the renderer does
# not see being written (uniform blocks, pointers, interstage values). Its low
# 32 bits name a table slot and the table stores the complete 64-bit key of the
# resident pair held by that slot: a consumer indexes the descriptor array only
# after all 64 bits compare equal. Slot 0 is the null entry (key 0); a zero,
# stale, foreign or non-resident token selects it. No value is truncated into
# an identity and no Vk handle is exposed.
HANDLE_TABLE_VERSION = 1
HANDLE_TABLE_SET = 2
HANDLE_TABLE_SLOTS = 4096
HANDLE_TABLE_KEY_BINDING = 103
HANDLE_TABLE_TYPES = {"sampler2D": 98, "sampler2DShadow": 99, "sampler2DArrayShadow": 100,
                      "samplerCube": 101, "sampler3D": 102}
SCALARS = {"float": (4, "f32"), "int": (4, "i32"), "uint": (4, "u32"),
           "double": (8, "f64"), "int64_t": (8, "i64"), "uint64_t": (8, "u64")}
BASELINE_CAPABILITIES = {0, 1, 46, 49, 50, 51}  # Matrix, Shader, SampledBuffer, StorageImageExtendedFormats, ImageQuery, DerivativeControl.
# Vulkan's SPIR-V environment permits capability49 in core1.0. The similarly
# named feature is a format guarantee, not a shader permission; every actual
# image still requires supported format properties before binding/dispatch.
CAPABILITY_FEATURES = {
    32: "shaderClipDistance", 5301: "shaderSampledImageArrayNonUniformIndexing", 5307: "shaderSampledImageArrayNonUniformIndexing",
    2: "geometryShader", 3: "tessellationShader", 9: "shaderFloat16", 10: "shaderFloat64",
    11: "shaderInt64", 22: "shaderInt16", 39: "shaderInt8", 25: "shaderImageGatherExtended",
    28: "shaderUniformBufferArrayDynamicIndexing", 29: "shaderSampledImageArrayDynamicIndexing",
    30: "shaderStorageBufferArrayDynamicIndexing", 31: "shaderStorageImageArrayDynamicIndexing",
    55: "shaderStorageImageReadWithoutFormat",
    56: "shaderStorageImageWriteWithoutFormat", 4427: "shaderDrawParameters", 5347: "bufferDeviceAddress",
}


class Unsupported(ValueError):
    def __init__(self, code: str, detail: str):
        self.code = code
        super().__init__(detail)


def capability_requirements(capabilities: list[int]) -> list[str]:
    unknown = sorted(set(capabilities) - BASELINE_CAPABILITIES - CAPABILITY_FEATURES.keys())
    if unknown:
        raise Unsupported("UNSUPPORTED_SPIRV_CAPABILITY", "capability has no proved baseline/actual-device feature contract: " + ", ".join(map(str, unknown)))
    return sorted({CAPABILITY_FEATURES[value] for value in capabilities if value in CAPABILITY_FEATURES})


def clean_comments(text: str) -> str:
    """Keep line positions; GLSL string syntax is excluded before this pass."""
    return re.sub(r"/\*.*?\*/|//[^\n]*", lambda m: "\n" * m[0].count("\n"), text, flags=re.S)


def preprocessing_contract(raw: bytes, stage: str, output: Path, stem: str, compiler: Path) -> dict:
    text = clean_comments(raw.decode("utf-8", "replace"))
    conditionals = re.findall(r"^\s*#\s*(?:if|elif|ifdef|ifndef)\b([^\n]*)", text, re.M)
    hardware = sorted(set(re.findall(r"\b(?:GL_\w+|__NV_\w+|__AMD_\w+|__INTEL_\w+)\b", "\n".join(conditionals))))
    # Only these original desktop branches have concrete evidence. Other
    # hardware predefines require a new capture/device contract, not guessing.
    expected = {"GL_ES": False, "GL_NV_gpu_shader5": True}
    if any(name not in expected for name in hardware):
        raise Unsupported("HARDWARE_PREPROCESS_BRANCH", "unknown original hardware conditional: " + ", ".join(name for name in hardware if name not in expected))
    if re.search(r"^\s*#\s*(?:define|undef)\s+(?:GL_\w+|__NV_\w+|__AMD_\w+|__INTEL_\w+)\b", text, re.M):
        raise Unsupported("HARDWARE_PREPROCESS_REDEFINE", "hardware predefines cannot be redefined by this translator")
    if not hardware:
        return {"engine": "pinned glslang -E", "hardware_macros": {}, "source_version_preserved_for_conditionals": True}
    if "GL_NV_gpu_shader5" in hardware and not re.search(r"#\s*extension\s+GL_NV_gpu_shader5\s*:\s*(?:require|enable)\b", text):
        raise Unsupported("HARDWARE_PREPROCESS_EVIDENCE", "vendor branch needs its captured enabled extension declaration")
    version = re.search(r"^\s*#version\s+(430|440|450)\b", text, re.M)
    if not version:
        raise Unsupported("HARDWARE_PREPROCESS_VERSION", "hardware branch requires captured desktop source version")
    probe = "#version " + version[1] + "\n"
    for index, name in enumerate(hardware):
        probe += f"#ifdef {name}\nconst int fgo_macro_{index}=1;\n#else\nconst int fgo_macro_{index}=0;\n#endif\n"
    path = output / (stem + ".macro-probe.glsl")
    path.write_text(probe, encoding="utf-8")
    result = subprocess.run([str(compiler), "-E", "-S", stage, str(path)], capture_output=True, timeout=30)
    if result.returncode:
        raise Unsupported("HARDWARE_PREPROCESS_PROBE", "pinned compiler hardware macro probe failed")
    active = result.stdout.decode("utf-8", "strict")
    observed = {}
    for index, name in enumerate(hardware):
        match = re.search(r"\bfgo_macro_" + str(index) + r"\s*=\s*([01])\s*;", active)
        if not match or bool(int(match[1])) != expected[name]:
            raise Unsupported("HARDWARE_PREPROCESS_MISMATCH", "pinned compiler differs from proved original hardware branch: " + name)
        observed[name] = expected[name]
    return {"engine": "pinned glslang -E", "hardware_macros": observed,
            "source_version_preserved_for_conditionals": True,
            "evidence": "desktop captured versions; BOOT-R3 native stages accepted enabled NV_gpu_shader5 dialect"}


def normalise_duplicate_else(raw: bytes, stage: str, output: Path, stem: str, compiler: Path) -> tuple[bytes, dict | None]:
    """A conditional with more than one #else, as the device's OpenGL compiler reads it.

    Measured with tests/guest_gl_else_probe.c on the actual OpenGL compiler: once
    a branch of the conditional has been taken, every later #else group is
    skipped; if no branch was taken before the first #else the stage does not
    compile at all. The extra #else lines are therefore blanked (their groups
    join the first #else group), and the pinned preprocessor must then prove
    that this first #else group is inactive. Line numbers are preserved.
    """
    text = raw.decode("utf-8", "replace")
    lines = text.split("\n")
    stack, extra, first = [], [], []
    for number, line in enumerate(lines):
        directive = re.match(r"\s*#\s*(if|ifdef|ifndef|elif|else|endif)\b", line)
        if not directive:
            continue
        word = directive[1]
        if word in ("if", "ifdef", "ifndef"):
            stack.append(None)
        elif not stack:
            return raw, None  # unbalanced: left to the pinned preprocessor's own diagnosis
        elif word == "else":
            if stack[-1] is None:
                stack[-1] = number
            else:
                extra.append(number)
                if stack[-1] not in first:
                    first.append(stack[-1])
        elif word == "endif":
            stack.pop()
    if not extra:
        return raw, None
    if stack:
        raise Unsupported("PREPROCESS_DUPLICATE_ELSE", "conditional with a repeated #else is not closed")
    normalised = list(lines)
    for number in extra:
        normalised[number] = ""
    probe = list(normalised)
    for number in first:
        probe[number] = probe[number].rstrip("\r") + "\n#error FGO_FIRST_ELSE_GROUP_ACTIVE"
    probe_path = output / (stem + ".else-probe.glsl")
    probe_path.write_text("\n".join(probe), encoding="utf-8", newline="")
    checked = subprocess.run([str(compiler), "-E", "-S", stage, str(probe_path)], capture_output=True, timeout=30)
    if checked.returncode:
        raise Unsupported("PREPROCESS_DUPLICATE_ELSE", "the first #else group of a repeated-#else conditional is active, or the stage does not preprocess: the device's OpenGL compiler rejects that form")
    return "\n".join(normalised).encode("utf-8"), {"version": 1, "extra_else_lines": [n + 1 for n in extra], "first_else_lines": [n + 1 for n in first],
            "rule": "after a taken branch every later #else group is skipped", "evidence": "owned probe tests/guest_gl_else_probe.c on the device's OpenGL compiler",
            "first_else_group_inactive_verified": True, "line_numbers_preserved": True}


def braces(text: str, start: int) -> int:
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "{":
            depth += 1
        elif text[i] == "}":
            depth -= 1
            if not depth:
                return i
    raise Unsupported("UNBALANCED_RECORD", "unterminated record declaration")


def normalize_terminal_main_semicolon(text: str) -> tuple[str,bool]:
    """Drop only the captured single empty declaration after main at EOF."""
    mains=list(re.finditer(r"\bvoid\s+main\s*\(\s*\)\s*\{",text))
    if len(mains)!=1:
        return text,False
    opening=text.index("{",mains[0].start());ending=braces(text,opening)
    suffix=text[ending+1:]
    if not re.fullmatch(r"\s*;\s*",suffix):
        return text,False
    semicolon=ending+1+suffix.index(";")
    return text[:semicolon]+text[semicolon+1:],True


def bounded_decimal(expression: str, minimum: int = 1, maximum: int = 1048576) -> int:
    """Captured macro expansion needs decimal literals in balanced parentheses.

    No identifiers, operators, calls or host evaluation are accepted. Broader
    constant expressions require their own evidence and integer semantics.
    """
    value = expression.strip()
    if len(value) > 256:
        raise Unsupported("POINTER_RECORD_ARRAY", "pointer target array expression exceeds bound")
    depth = 0
    while value.startswith("(") and value.endswith(")"):
        depth += 1
        if depth > 16:
            raise Unsupported("POINTER_RECORD_ARRAY", "pointer target array parentheses exceed bound")
        value = value[1:-1].strip()
    if not re.fullmatch(r"[0-9]{1,9}", value):
        raise Unsupported("POINTER_RECORD_ARRAY", "only a decimal array literal with balanced parentheses is proved")
    count = int(value)
    if count < minimum or count > maximum:
        raise Unsupported("POINTER_RECORD_ARRAY", "pointer target array bound is unsupported")
    return count


def scalar_array_count(expression: str) -> int:
    return bounded_decimal(expression)


# Pointer-target layout: the published rules (1)..(10) of the vendor
# shader-buffer-load extension, "nearly identical to std140" without rounding
# arrays (or records) up to vec4 alignment, i.e. the std430 rule set that the
# translated buffer_reference blocks request. The compiler's own offsets and
# strides are compared with this derivation after compilation.
VECTOR_SCALARS = {"vec": "float", "ivec": "int", "uvec": "uint", "dvec": "double", "i64vec": "int64_t", "u64vec": "uint64_t"}


def pointer_member_shape(text: str, typ: str, depth: int = 0) -> dict:
    """bytes, alignment and scalar kind of one unsized member type under rules (1)..(3), (5), (9)."""
    if typ == "bool":
        return {"bytes": 4, "alignment": 4, "kind": "u32"}
    if typ in SCALARS:
        width, kind = SCALARS[typ]
        return {"bytes": width, "alignment": width, "kind": kind}
    vector = re.fullmatch(r"(vec|ivec|uvec|dvec|i64vec|u64vec)([234])", typ)
    if vector:
        width, kind = SCALARS[VECTOR_SCALARS[vector[1]]]
        components = int(vector[2])
        return {"bytes": width * components, "alignment": width * (2 if components == 2 else 4), "kind": kind + "x" + vector[2]}
    matrix = re.fullmatch(r"mat([234])(?:x([234]))?", typ)
    if matrix:
        columns, rows = int(matrix[1]), int(matrix[2] or matrix[1])
        column_alignment = 4 * (2 if rows == 2 else 4)
        return {"bytes": columns * column_alignment, "alignment": column_alignment, "kind": "f32m%dx%d" % (columns, rows)}
    if depth >= 4 or not re.fullmatch(r"[A-Za-z_]\w*", typ):
        raise Unsupported("POINTER_RECORD_LAYOUT", "pointer target member type has no layout rule: " + typ)
    nested = scalar_record_layout(text, typ, depth + 1)
    return {"bytes": nested["stride"], "alignment": nested["alignment"], "kind": "record " + typ, "record": nested}


def scalar_record_layout(text: str, name: str, depth: int = 0) -> dict:
    matches = list(re.finditer(r"\bstruct\s+" + re.escape(name) + r"\s*\{", text))
    if len(matches) != 1:
        raise Unsupported("POINTER_RECORD_DEFINITION", "pointer target needs exactly one top-level record")
    match = matches[0]
    opening = text.index("{", match.start())
    ending = braces(text, opening)
    body = text[opening + 1:ending]
    if "{" in body:
        raise Unsupported("POINTER_RECORD_LAYOUT", "record declared inside a pointer target is not established")
    offset, alignment, fields = 0, 1, []
    for declaration in body.split(";"):
        if not declaration.strip():
            continue
        head = re.fullmatch(r"\s*(\w+)\s*(\*?)\s*(.+?)\s*", declaration, re.S)
        if not head:
            raise Unsupported("POINTER_RECORD_LAYOUT", "pointer target declaration form is not established")
        for declarator in head[3].split(","):
            field = re.fullmatch(r"\s*(\w+)\s*(?:\[\s*([^\[\]]+)\s*\])?\s*", declarator)
            if not field:
                raise Unsupported("POINTER_RECORD_LAYOUT", "pointer target declarator form is not established")
            # A pointer member is one 64-bit unsigned address value.
            shape = {"bytes": 8, "alignment": 8, "kind": "address " + head[1]} if head[2] else pointer_member_shape(text, head[1], depth)
            count = scalar_array_count(field[2]) if field[2] else 1
            stride = (shape["bytes"] + shape["alignment"] - 1) // shape["alignment"] * shape["alignment"]
            offset = (offset + shape["alignment"] - 1) // shape["alignment"] * shape["alignment"]
            fields.append({"name": field[1], "kind": shape["kind"], "offset": offset,
                           "bytes": stride * count if field[2] else shape["bytes"],
                           "array_elements": count if field[2] else None, "array_stride": stride if field[2] else None})
            offset += stride * count if field[2] else shape["bytes"]
            alignment = max(alignment, shape["alignment"])
    if not fields:
        raise Unsupported("POINTER_RECORD_EMPTY", "empty pointer target")
    return {"type": name, "alignment": alignment, "stride": (offset + alignment - 1) // alignment * alignment,
            "fields": fields, "definition_end": ending + 1,
            "layout_rules": "vendor shader-buffer-load rules (1)..(10); equal to std430"}


def map_resource_bindings(text: str) -> tuple[str, list[dict]]:
    """Preserve GL's distinct binding domains in four explicit Vulkan sets."""
    qualifiers = r"(?:(?:readonly|writeonly|coherent|volatile|restrict|const|highp|mediump|lowp)\s+)*"
    declaration = re.compile(r"(?P<layout>layout\s*\((?P<values>(?:[^()]|\([^()]*\))*)\)\s*)?" +
                             qualifiers + r"(?P<storage>uniform|buffer)\s+" + qualifiers +
                             r"(?P<type>[A-Za-z_]\w*)\s*(?P<body>\{|[A-Za-z_]\w*)")
    mappings, edits, covered, identities = [], [], set(), set()
    for match in declaration.finditer(text):
        storage_position = match.start("storage")
        covered.add(storage_position)
        typ, block = match["type"], match["body"] == "{"
        if block and re.search(r"\bbuffer_reference\b", match["values"] or ""):
            continue  # Physical address blocks are not descriptor resources.
        domain = "SSBO" if match["storage"] == "buffer" else "UBO" if block else "SAMPLED" if re.fullmatch(r"[iu]?sampler\w+", typ) else "IMAGE" if re.fullmatch(r"[iu]?image\w+", typ) else None
        if not domain:
            continue  # Ordinary loose uniforms use the separate stage block.
        if not match["layout"]:
            raise Unsupported("RESOURCE_BINDING_REQUIRED", "resource needs explicit original GL binding: " + typ)
        values = match["values"]
        if re.search(r"\bset\s*=", values):
            raise Unsupported("RESOURCE_ORIGINAL_SET", "captured OpenGL resource cannot supply a Vulkan set")
        bindings = list(re.finditer(r"\bbinding\s*=\s*([^,]+)", values))
        if len(bindings) != 1:
            raise Unsupported("RESOURCE_BINDING_REQUIRED", "resource needs one explicit original GL binding: " + typ)
        literal = bindings[0][1].strip()
        for _ in range(16):
            if literal.startswith("(") and literal.endswith(")"):
                literal = literal[1:-1].strip()
            else:
                break
        if not re.fullmatch(r"[0-9]{1,9}", literal):
            raise Unsupported("RESOURCE_BINDING_CONSTANT", "resource binding requires a proved decimal literal")
        original = int(literal)
        if original > 65535 or (domain in ("SAMPLED", "IMAGE") and original >= 48):
            raise Unsupported("RESOURCE_BINDING_RANGE", "resource binding outside the implemented domain bounds")
        identity = (domain, original)
        if identity in identities and not (domain == "UBO" and block):
            raise Unsupported("RESOURCE_BINDING_ALIAS", "multiple declarations alias one original binding domain")
        # Two uniform blocks may name one original binding point (they read the
        # same bound range). Both keep that point; the compiled module must
        # then contain at most one of them, which is checked after compilation.
        identities.add(identity)
        target_set = {"UBO": 0, "SSBO": 1, "SAMPLED": 2, "IMAGE": 2}[domain]
        target_binding = original + (48 if domain == "IMAGE" else 0)
        name = typ if block else match["body"]
        mappings.append({"domain": domain, "gl_binding": original, "set": target_set,
                         "binding": target_binding, "name": name})
        replaced = values[:bindings[0].start()] + "binding = " + str(target_binding) + values[bindings[0].end():]
        edits.append((match.start("layout"), match.end("layout"), "layout(" + replaced + ", set = " + str(target_set) + ") "))
        if not block:
            trailer = text[match.end():]
            if not re.match(r"\s*(?:\[[^\[\]]+\]\s*)?;", trailer):
                raise Unsupported("RESOURCE_DECLARATION", "multiple/unknown opaque resource declarations are unsupported")
    if any(word.start() not in covered for word in re.finditer(r"\b(?:uniform|buffer)\b", text)):
        raise Unsupported("RESOURCE_DECLARATION", "unrecognized uniform/storage declaration")
    for start, end, replacement in sorted(edits, reverse=True):
        text = text[:start] + replacement + text[end:]
    return text, mappings


def lower_packed_light_pointer(text: str, stage: str) -> tuple[str, list[dict], dict | None]:
    if not re.search(r"#extension\s+GL_NV_shader_buffer_load\s*:\s*(?:enable|require)\b", text):
        return text, [], None
    declaration = re.compile(r"\bconst\s+Light\s*\*\s*(\w+)\s*=\s*\(\s*const\s+Light\s*\*\s*\)\s*packPtr\s*\(\s*floatBitsToUint\s*\(\s*g_constants\s*\[\s*3\s*\]\s*\.\s*zw\s*\)\s*\)\s*;")
    matches = list(declaration.finditer(text))
    record = re.search(r"\bstruct\s+Light\s*\{\s*vec4\s+m_sphere\s*;\s*vec4\s+m_color\s*;\s*\}\s*;", text)
    uniform = re.search(r"layout\s*\(\s*location\s*=\s*0\s*\)\s*uniform\s+vec4\s+g_constants\s*\[\s*5\s*\]\s*;", text)
    main = re.search(r"\bvoid\s+main\s*\(\s*\)\s*\{", text)
    if stage != "vert" or len(matches) != 1 or not record or not uniform or not main:
        return text, [], None  # not this fixed contract: left for the general local-pointer lowering
    match = matches[0]
    opening = text.index("{", main.start())
    if not opening < match.start() < braces(text, opening):
        raise Unsupported("PACKED_LIGHT_POINTER_SCOPE", "packed Light pointer must be local to main")
    name = match[1]
    use = re.compile(r"\b" + re.escape(name) + r"\s*\[\s*([A-Za-z_]\w*|[0-9]+)\s*\]\s*\.\s*(m_sphere|m_color)\b")
    body = text[:match.start()] + text[match.end():]
    uses = list(use.finditer(body))
    if not uses or re.search(r"\b" + re.escape(name) + r"\b", use.sub("", body)):
        raise Unsupported("PACKED_LIGHT_POINTER_USE", "packed Light pointer has unproved alias, arithmetic, write or whole-record use")
    # Demand only simple read-to-local declarations. Other lvalues, mutations
    # or out/inout arguments need their own semantics; const is not a shortcut.
    for access in uses:
        prefix = body[:access.start()].rsplit(";", 1)[-1].rsplit("{", 1)[-1]
        if not re.fullmatch(r"\s*(?:const\s+)?vec4\s+\w+\s*=\s*", prefix) or not re.match(r"\s*;", body[access.end():]):
            raise Unsupported("PACKED_LIGHT_POINTER_USE", "only proved vec4 local reads of Light members are supported")
    replacement = "FgoPackedLightRef " + name + " = FgoPackedLightRef(packUint2x32(floatBitsToUint(g_constants[3].zw)));"
    text = text[:match.start()] + replacement + text[match.end():]
    text = use.sub(lambda value: name + ".elements[" + value[1] + "]." + value[2], text)
    record = re.search(r"\bstruct\s+Light\s*\{\s*vec4\s+m_sphere\s*;\s*vec4\s+m_color\s*;\s*\}\s*;", text)
    text = text[:record.end()] + "\nlayout(buffer_reference,std430,buffer_reference_align=16) readonly buffer FgoPackedLightRef { Light elements[]; };\n" + text[record.end():]
    target = {"type": "Light", "alignment": 16, "stride": 32,
              "fields": [{"name": "m_sphere", "kind": "f32x4", "offset": 0, "bytes": 16},
                         {"name": "m_color", "kind": "f32x4", "offset": 16, "bytes": 16}]}
    contract = {"local": name, "type": "Light", "readonly": True, "uniform": "g_constants", "gl_location": 0,
                "array_element": 3, "components": "zw", "low32_component": "z", "high32_component": "w",
                "conversion": "packUint2x32(floatBitsToUint(g_constants[3].zw))",
                "primary_spec": "https://registry.khronos.org/OpenGL/extensions/NV/NV_shader_buffer_load.txt",
                "spec_sections": "Shader Memory Access and packPtr; revision8/August8,2010",
                "source_layout": "two vec4 members at0/16; struct array stride32 and alignment16",
                "dispatch_requirements": "real resident GPU range,16-byte aligned address and light_count*32 bounds must be verified before execution",
                "execution_tested": False}
    return text, [target], contract


def verify_projected_mask(text: str, after_position: int) -> dict:
    sampler=re.search(r"layout\s*\(\s*binding\s*=\s*([^,]+?)\s*\)\s*uniform\s+sampler2D\s+g_mask_sampler\s*;",text)
    operations=list(re.finditer(r"\bresult\s*\.\s*a\s*\*=\s*textureLod\s*\(\s*g_mask_sampler\s*,\s*frg\s*\.\s*mask_texcoord\s*\.\s*xy\s*/\s*frg\s*\.\s*mask_texcoord\s*\.\s*z\s*,\s*0(?:\.0*)?f?\s*\)\s*\.\s*a\s*;",text))
    main=re.search(r"\bvoid\s+main\s*\(\s*\)\s*\{",text)
    main_end=braces(text,text.index("{",main.start()))if main else 0
    if not sampler or bounded_decimal(sampler[1],0,65535)!=0 or len(operations)!=1 or operations[0].start()<=after_position or operations[0].end()>main_end or len(re.findall(r"\bmask_texcoord\b",text))!=3 or len(re.findall(r"\bg_mask_sampler\b",text))!=2:
        raise Unsupported("TEXTURE64_MASK_CASE","only the proved post-sample projected vec3 mask coordinate and sampler2D binding0 alpha multiplication are supported")
    return {"uniform":"g_mask_sampler","gl_binding":0,"descriptor_set":2,"descriptor_binding":0,
            "input_member":"mask_texcoord","input_components":3,
            "operation":"post-sample alpha *= textureLod(mask, mask_xy / mask_z, 0).a","mask_source_unchanged":True}


def lower_texture64_bounded(text: str, stage: str) -> tuple[str, dict | None]:
    constructor = re.compile(r"\bsampler2D\s*\(\s*packUint2x32\s*\(\s*floatBitsToUint\s*\(\s*g_constants\s*\[\s*(\w+)\s*\]\s*\.\s*xy\s*\)\s*\)\s*\)")
    constructors = list(constructor.finditer(text))
    if not constructors:
        return text, None
    uniform = re.search(r"layout\s*\(\s*location\s*=\s*([^,]+?)\s*\)\s*uniform\s+vec4\s+g_constants\s*\[\s*([^\]]+)\s*\]\s*;", text)
    coordinates = re.search(r"\bin\s+VertexData\s*\{\s*vec4\s+color\s*;\s*vec2\s+texcoords\s*\[\s*([^\]]+)\s*\]\s*;\s*(vec3\s+mask_texcoord\s*;\s*)?\}\s*frg\s*;",text)
    loops = list(re.finditer(r"\bfor\s*\(\s*int\s+(\w+)\s*=\s*0\s*;\s*\1\s*<\s*([^;]+)\s*;\s*\+\+\s*\1\s*\)\s*\{", text))
    if stage != "frag" or len(constructors) != 1 or not uniform or not coordinates or len(loops) != 1:
        raise Unsupported("TEXTURE64_CONSUMER_CASE", "only one proved fragment full64 uniform-token consumer is supported")
    count = bounded_decimal(uniform[2])
    if bounded_decimal(uniform[1],0,65535) != 0 or not 1<=count<=TEXTURE64_CONSUMER_LIMIT or bounded_decimal(loops[0][2]) != count or bounded_decimal(coordinates[1]) != count:
        raise Unsupported("TEXTURE64_CONSUMER_COUNT", "bounded location0 uniform/coordinate arrays and ordered loop must have the same count1..8")
    loop, call = loops[0], constructors[0]
    opening = text.index("{", loop.start());ending = braces(text,opening)
    mask = None
    if coordinates[2]:
        mask=verify_projected_mask(text,ending)
    index = loop[1]
    if call[1] != index or not opening < call.start() < ending:
        raise Unsupported("TEXTURE64_CONSUMER_INDEX", "constructor must use the proved one-iteration loop index")
    body = text[opening+1:ending]
    # The index can only select the two evidenced arrays, never escape to an
    # out/inout helper or mutate through an alias inside the loop.
    indexed = re.sub(r"\b(?:g_constants|frg\s*\.\s*texcoords)\s*\[\s*"+re.escape(index)+r"\s*\]", "", body)
    if re.search(r"\b"+re.escape(index)+r"\b", indexed):
        raise Unsupported("TEXTURE64_CONSUMER_ALIAS", "loop index has an unproved use or mutation")
    if not re.search(r"\bfloatBitsToUint\s*\(\s*g_constants\s*\[\s*"+re.escape(index)+r"\s*\]\s*\.\s*z\s*\)",body):
        raise Unsupported("TEXTURE64_UNIFORM_LIFETIME", "original vec4 combiner use must keep the full uniform record active")
    before = text[:call.start()]
    after = text[call.end():]
    if not re.search(r"\btextureLod\s*\(\s*$", before) or not re.match(r"\s*,\s*frg\s*\.\s*texcoords\s*\[\s*"+re.escape(index)+r"\s*\]\s*,\s*0(?:\.0*)?f?\s*\)",after):
        raise Unsupported("TEXTURE64_CONSUMER_USE", "constructor must be the proved sampler2D textureLod coordinate consumer")
    if count == 1:
        text = before+"FgoTexture64Samplers[0]"+after
    else:
        if re.search(r"\b(?:break|continue|return|discard|for|while|do)\b",body):
            raise Unsupported("TEXTURE64_CONSUMER_CONTROL", "bounded unrolling cannot change loop control or nested loops")
        ordered = []
        for element in range(count):
            iteration = constructor.sub("FgoTexture64Samplers["+str(element)+"]",body)
            iteration = re.sub(r"\b"+re.escape(index)+r"\b",str(element),iteration)
            ordered.append("{\n"+iteration+"\n}")
        text = text[:loop.start()]+"\n".join(ordered)+text[ending+1:]
    return text,{"version":1,"uniform":"g_constants","gl_location":0,"array_elements":count,
                 "token_components":"xy","low32_component":"x","high32_component":"y",
                 "descriptor_set":2,"descriptor_binding":96,"descriptor_count":count,"consumer_slot":0,
                 "iteration_order":list(range(count)),"loop_unrolled":count>1,
                 "token_mapping":"full64 host lookup to fixed per-program consumer slot; never truncate into an index",
                 "host_full64_preflight_required":True,"immutable_uniform_snapshot_required":True,
                 "resident_sampler2D_tuple_required":True,"retain_until_gpu_completion_required":True,
                 "draw_ready":False,"execution_tested":False,"mask_contract":mask}


def lower_texture64_constant_alias(text: str,stage: str) -> tuple[str,dict|None]:
    aliases=list(re.finditer(r"\buint64_t\s+(\w+)\s*=\s*packUint2x32\s*\(\s*floatBitsToUint\s*\(\s*g_constants\s*\[\s*0\s*\]\s*\.\s*xy\s*\)\s*\)\s*;",text))
    if not aliases:return text,None
    uniform=re.search(r"layout\s*\(\s*location\s*=\s*([^,]+?)\s*\)\s*uniform\s+vec4\s+g_constants\s*\[\s*([^\]]+)\s*\]\s*;",text)
    inputs=re.search(r"\bin\s+VertexData\s*\{\s*vec4\s+font_color\s*;\s*vec4\s+edge_color\s*;\s*vec2\s+texcoord\s*;\s*(vec3\s+mask_texcoord\s*;\s*)?\}\s*frg\s*;",text)
    material_inputs=re.search(r"\bin\s+VertexData\s*\{\s*vec4\s+color\s*;\s*vec4\s+texcoord\s*;\s*flat\s+ivec2\s+material_params\s*;\s*\}\s*frg\s*;",text)
    main=re.search(r"\bvoid\s+main\s*\(\s*\)\s*\{",text)
    if stage!="frag" or len(aliases)!=1 or not uniform or not(inputs or material_inputs) or not main or bounded_decimal(uniform[1],0,65535)!=0 or bounded_decimal(uniform[2])!=1:
        raise Unsupported("TEXTURE64_ALIAS_CASE","only the proved font fragment location0 vec4[1] constant full64 alias is supported")
    alias=aliases[0];name=alias[1];main_end=braces(text,text.index("{",main.start()))
    if not main.end()<=alias.start()<main_end or len(re.findall(r"\bg_constants\b",text))!=2:
        raise Unsupported("TEXTURE64_ALIAS_STORAGE","alias must be local to main and the uniform must have no other use")
    constructors=list(re.finditer(r"\bsampler2D\s*\(\s*"+re.escape(name)+r"\s*\)",text))
    if not 1<=len(constructors)<=13:
        raise Unsupported("TEXTURE64_ALIAS_READS","only the bounded center/offset sample family is proved")
    centers=0;offsets=[];material_coordinates=[]
    if material_inputs:
        condition=re.search(r"\bconst\s+int\s+texture_count\s*=\s*frg\s*\.\s*material_params\s*\.\s*x\s*;\s*if\s*\(\s*1\s*==\s*texture_count\s*\)\s*\{",text)
        if not condition or len(constructors)!=2:
            raise Unsupported("TEXTURE64_MATERIAL_ALIAS","only the proved conditional two-read material alias is supported")
        condition_end=braces(text,text.index("{",condition.start()))
        if not condition.end()<=alias.start()<condition_end or any(not alias.end()<=call.start()<condition_end for call in constructors):
            raise Unsupported("TEXTURE64_MATERIAL_ALIAS","alias and both reads must stay in the proved material-count branch")
    for call in constructors:
        if material_inputs:
            prefix=re.search(r"\b((?:const\s+)?(?:vec4|float))\s+\w+\s*=\s*textureLod\s*\(\s*$",text[:call.start()])
            suffix=re.match(r"\s*,\s*frg\s*\.\s*texcoord\s*\.\s*(xy|zw)\s*,\s*0(?:\.0*)?f?\s*\)(\s*\.\s*a)?\s*;",text[call.end():])
            if not prefix or not suffix or (suffix[1]=="xy" and(prefix[1]!="vec4" or suffix[2])) or(suffix[1]=="zw" and(prefix[1]!="const float" or not suffix[2])):
                raise Unsupported("TEXTURE64_MATERIAL_ALIAS","material reads must preserve vec4 XY and const float ZW-alpha at LOD0")
            material_coordinates.append(suffix[1]);continue
        prefix=re.search(r"\b(texture|textureOffset)\s*\(\s*$",text[:call.start()])
        if not prefix or not alias.end()<=call.start()<main_end:
            raise Unsupported("TEXTURE64_ALIAS_USE","alias must be a proved sampler2D alpha sample in main")
        suffix=text[call.end():]
        if prefix[1]=="texture":
            if not re.match(r"\s*,\s*frg\s*\.\s*texcoord\s*\)\s*\.\s*a\b",suffix):
                raise Unsupported("TEXTURE64_ALIAS_USE","center sample coordinates/result are unproved")
            centers+=1
        else:
            offset=re.match(r"\s*,\s*frg\s*\.\s*texcoord\s*,\s*ivec2\s*\(\s*([+-]?\s*[0-2])\s*,\s*([+-]?\s*[0-2])\s*\)\s*\)\s*\.\s*a\b",suffix)
            values=tuple(int(re.sub(r"\s+","",offset[k]))for k in (1,2))if offset else None
            if values not in {(-1,0),(1,0),(0,-1),(0,1),(-2,0),(2,0),(0,-2),(0,2),(-1,-1),(1,-1),(-1,1),(1,1)}:
                raise Unsupported("TEXTURE64_ALIAS_OFFSET","only the captured constant outline offsets are supported")
            offsets.append(list(values))
    if(material_inputs and material_coordinates!=["xy","zw"])or(not material_inputs and centers!=1):
        raise Unsupported("TEXTURE64_ALIAS_READS","exactly one center sample is required")
    mask=verify_projected_mask(text,max(call.end()for call in constructors))if inputs and inputs[1]else None
    edits=[(alias.start(),alias.end(),"")]+[(call.start(),call.end(),"FgoTexture64Samplers[0]")for call in constructors]
    for start,end,replacement in sorted(edits,reverse=True):text=text[:start]+replacement+text[end:]
    if re.search(r"\b"+re.escape(name)+r"\b",text):
        raise Unsupported("TEXTURE64_ALIAS_MUTATION","unknown alias reads, writes or escapes are unsupported")
    return text,{"version":2,"kind":"conditional material handle alias"if material_inputs else "constant font handle alias","uniform":"g_constants","gl_location":0,
                 "array_elements":1,"token_components":"xy","low32_component":"x","high32_component":"y",
                 "descriptor_set":2,"descriptor_binding":96,"descriptor_count":1,"consumer_slot":0,
                 "host_only_storage":True,"host_full64_preflight_required":True,"immutable_uniform_snapshot_required":True,
                 "resident_sampler2D_tuple_required":True,"retain_until_gpu_completion_required":True,
                 "center_samples":centers,"constant_offsets":offsets,"sample_operations_unchanged":True,
                 "material_coordinates":material_coordinates,"conditional_sampling":"frg.material_params.x == 1"if material_inputs else None,
                 "draw_ready":False,"execution_tested":False,"mask_contract":mask}


def lower_texture64_vertex_size(text: str,stage: str) -> tuple[str,dict|None]:
    query=re.compile(r"\btextureSize\s*\(\s*(sampler2D\s*\(\s*packUint2x32\s*\(\s*floatBitsToUint\s*\(\s*g_constants\s*\[\s*0\s*\]\s*\.\s*xy\s*\)\s*\)\s*\))\s*,\s*0\s*\)")
    matches=list(query.finditer(text))
    if not matches:return text,None
    uniform=re.search(r"layout\s*\(\s*location\s*=\s*([^,]+?)\s*\)\s*uniform\s+vec4\s+g_constants\s*\[\s*([^\]]+)\s*\]\s*;",text)
    main=re.search(r"\bvoid\s+main\s*\(\s*\)\s*\{",text)
    if stage!="vert" or len(matches)!=1 or not uniform or not main or bounded_decimal(uniform[1],0,65535)!=0 or bounded_decimal(uniform[2])!=1 or len(re.findall(r"\bg_constants\b",text))!=2:
        raise Unsupported("TEXTURE64_VERTEX_QUERY_CASE","only one vertex location0 vec4[1] full64 textureSize LOD0 query is proved")
    match=matches[0];ending=braces(text,text.index("{",main.start()))
    if not main.end()<=match.start()<ending:
        raise Unsupported("TEXTURE64_VERTEX_QUERY_SCOPE","textureSize query must remain in main")
    text=text[:match.start(1)]+"FgoTexture64Samplers[0]"+text[match.end(1):]
    return text,{"version":2,"kind":"vertex textureSize constant full64 handle","uniform":"g_constants","gl_location":0,
                 "array_elements":1,"token_components":"xy","low32_component":"x","high32_component":"y",
                 "descriptor_set":2,"descriptor_binding":96,"descriptor_count":1,"consumer_slot":0,
                 "host_only_storage":True,"host_full64_preflight_required":True,"immutable_uniform_snapshot_required":True,
                 "resident_sampler2D_tuple_required":True,"retain_until_gpu_completion_required":True,
                 "query_operation":"textureSize(sampler2D(full token),0)","query_operation_unchanged":True,
                 "draw_ready":False,"execution_tested":False}


def parentheses(text: str, start: int) -> int:
    depth = 0
    for i in range(start, len(text)):
        if text[i] == "(":
            depth += 1
        elif text[i] == ")":
            depth -= 1
            if not depth:
                return i
    raise Unsupported("UNBALANCED_EXPRESSION", "unterminated constructor argument")


def lower_texture64_handle_table(text: str, stage: str) -> tuple[str, dict | None]:
    """Every remaining sampler-from-uint64 constructor becomes a full-key table lookup.

    The argument expression is kept verbatim and evaluated once by the lookup
    function, whose parameter type makes the compiler reject anything that is
    not a 64-bit unsigned scalar. The sampling call around it is not touched.
    """
    constructor = re.compile(r"\b([iu]?sampler\w+)\s*\(")
    edits, used, forms = [], {}, []
    position = 0
    while True:
        match = constructor.search(text, position)
        if not match:
            break
        opening = match.end() - 1
        ending = parentheses(text, opening)
        argument = text[opening + 1:ending]
        position = ending + 1
        typ = match[1]
        if typ not in HANDLE_TABLE_TYPES:
            raise Unsupported("TEXTURE64_TABLE_TYPE", "handle constructor of an unlisted sampler type: " + typ)
        if not argument.strip() or "," in re.sub(r"\([^()]*\)|\[[^\[\]]*\]", "", argument) or constructor.search(argument) or re.search(r"[;{}]", argument):
            raise Unsupported("TEXTURE64_TABLE_ARGUMENT", "handle constructor needs exactly one scalar token expression")
        used[typ] = used.get(typ, 0) + 1
        forms.append(re.sub(r"\s+", "", re.sub(r"\[[^\[\]]*\]", "[]", argument)))
        edits.append((match.start(), ending + 1, "FgoHandle_" + typ + "[nonuniformEXT(FgoHandleSlot(" + argument + "))]"))
    if not edits:
        return text, None
    if re.search(r"\bFgoHandle", text):
        raise Unsupported("TEXTURE64_TABLE_NAME", "private handle-table name collides with source")
    for start, end, replacement in sorted(edits, reverse=True):
        text = text[:start] + replacement + text[end:]
    return text, {"version": HANDLE_TABLE_VERSION, "kind": "full64 handle table", "descriptor_set": HANDLE_TABLE_SET,
                  "slots": HANDLE_TABLE_SLOTS, "key_binding": HANDLE_TABLE_KEY_BINDING,
                  "sampler_bindings": {typ: HANDLE_TABLE_TYPES[typ] for typ in sorted(used)},
                  "constructors": used, "token_expressions": sorted(set(forms)),
                  "slot_selector": "low 32 bits of the token, in range, else 0",
                  "identity_check": "table key (two 32-bit words) equals the complete token, else slot 0",
                  "null_slot": 0, "token_expression_unchanged": True, "sampling_operation_unchanged": True,
                  "truncated_identity": False, "native_handle_exposed": False,
                  "table_must_hold_resident_pairs_only": True, "retain_until_gpu_completion_required": True,
                  "draw_ready": False, "execution_tested": False}


def handle_table_preamble(contract: dict) -> str:
    lines = ["layout(set=%d,binding=%d,std430) readonly buffer FgoHandleKeyTable{uvec2 key[%d];}FgoHandleKeys;" %
             (contract["descriptor_set"], contract["key_binding"], contract["slots"])]
    for typ, binding in sorted(contract["sampler_bindings"].items(), key=lambda item: item[1]):
        lines.append("layout(set=%d,binding=%d) uniform %s FgoHandle_%s[%d];" % (contract["descriptor_set"], binding, typ, typ, contract["slots"]))
    lines.append("uint FgoHandleSlot(uint64_t token){uvec2 words=unpackUint2x32(token);uint slot=words.x<%du?words.x:0u;"
                 "return all(equal(FgoHandleKeys.key[slot],words))?slot:0u;}" % contract["slots"])
    return "\n".join(lines)


def lower_local_pointers(text: str, stage: str) -> tuple[str, list[dict]]:
    """Local pointers whose address is built in the stage itself.

    Two reached initialisers: packPtr(<two 32-bit words>) and
    (T *)((uint64_t *)(<pointer member>) - <n>), i.e. the address <n> 64-bit
    units below a pointer member. The address expression is kept; the pointer
    becomes a buffer reference of the declared target type, laid out by the
    vendor rules. Uses: indexed element access, and the atomic counter
    functions on the pointer itself (element 0).
    """
    declaration = re.compile(r"\b(?:const\s+)?([A-Za-z_]\w*)\s*\*\s*([A-Za-z_]\w*)\s*=\s*\(\s*(?:const\s+)?([A-Za-z_]\w*)\s*\*\s*\)\s*")
    results = []
    while True:
        match = declaration.search(text)
        if not match:
            break
        typ, name = match[1], match[2]
        if match[3] != typ:
            raise Unsupported("LOCAL_POINTER_CAST", "local pointer is initialised through a cast to another target type")
        ending = text.index(";", match.end())
        initialiser = text[match.end():ending].strip()
        packed = re.fullmatch(r"packPtr\s*\((.*)\)", initialiser, re.S)
        below = re.fullmatch(r"\(\s*\(\s*uint64_t\s*\*\s*\)\s*\(\s*([A-Za-z_]\w*)\s*\)\s*-\s*([0-9]{1,4})\s*\)", initialiser)
        if packed and parentheses(initialiser, initialiser.index("(")) == len(initialiser) - 1:
            address = "packUint2x32(" + packed[1] + ")"
            source = {"kind": "packed words", "expression_unchanged": True}
        elif below:
            address = "(uint64_t(" + below[1] + ") - " + str(8 * int(below[2])) + "ul)"
            source = {"kind": "below pointer member", "member": below[1], "units_of_8_bytes": int(below[2])}
        else:
            raise Unsupported("LOCAL_POINTER_SOURCE", "local pointer initialiser is not one of the reached address forms")
        if typ in SCALARS:
            if typ not in ("int", "uint"):
                raise Unsupported("LOCAL_POINTER_TARGET", "only 32-bit integer scalar targets are reached")
            reference = "FgoScalarRef_" + typ
        elif re.search(r"\bstruct\s+" + re.escape(typ) + r"\s*\{", text):
            reference = "FgoRef_" + typ
        else:
            raise Unsupported("LOCAL_POINTER_TARGET", "local pointer target type is not declared")
        text = text[:match.start()] + reference + " " + name + " = " + reference + "(" + address + ")" + text[ending:]
        tail_start = match.start() + len(reference) + len(name) + 4
        head, tail = text[:tail_start], text[tail_start:]
        tail = re.sub(r"\b(atomic(?:Add|And|Or|Xor|Min|Max|Exchange|CompSwap))\s*\(\s*" + re.escape(name) + r"\s*,", lambda m: m[1] + "(" + name + ".elements[0],", tail)
        tail = re.sub(r"\*\s*" + re.escape(name) + r"\b(?!\s*[\[.])", name + ".elements[0]", tail) if re.search(r"[=(,+\-*/]\s*\*\s*" + re.escape(name) + r"\b", tail) else tail
        tail = re.sub(r"\b" + re.escape(name) + r"\s*\[", name + ".elements[", tail)
        text = head + tail
        if re.search(r"\b" + re.escape(name) + r"\b(?!\s*(?:=\s*" + re.escape(reference) + r"\(|\.elements\[))", text):
            raise Unsupported("LOCAL_POINTER_USE", "local pointer use other than element access or an atomic counter operation")
        results.append({"name": name, "type": typ, "reference": reference, "scalar_target": typ in SCALARS, "address_source": source,
                        "address_is_guest_value": True, "range_and_residency_checked_here": False, "execution_tested": False})
    return text, results


def lower_workgroup_existential(text: str, stage: str) -> tuple[str, dict | None]:
    """Replace only the reached warp-elected counter's sole boolean observer.

    The internal count changes. The proven >0 observation does not: a partition
    has a true vote iff at least one member is true, regardless of its topology.
    No NV lane mask, subgroup size, lane ordering or numeric count is emulated.
    """
    nv_decl = re.search(r"#extension\s+GL_NV_shader_thread_group\s*:\s*(?:enable|require)\b", text)
    if not nv_decl or not re.search(r"\b(?:activeThreadsNV|ballotThreadNV|gl_ThreadInWarpNV)\b",text):
        return text, None
    compact = re.sub(r"\s+", "", text)
    # The voted value's name is the source's own (two reached spellings); every
    # structural requirement below is unchanged and applies to that name.
    voted = re.search(r"boolhave_valid_ao=\(0!=ballotThreadNV\(([A-Za-z_]\w*)<1\.f\)\);", compact)
    value = voted[1] if voted else "min_shadow"
    block = ("uintactiveThreads=activeThreadsNV();uintfirstLaneId=findLSB(activeThreads);"
             "boolhave_valid_ao=(0!=ballotThreadNV(" + value + "<1.f));"
             "if((firstLaneId==gl_ThreadInWarpNV)&&have_valid_ao){atomicAdd(s_have_valid_texel,1);}")
    init = "if(0==(gl_LocalInvocationID.x+gl_LocalInvocationID.y)){s_have_valid_texel=0;memoryBarrierShared();}barrier();"
    post = "memoryBarrierShared();barrier();"
    local = re.search(r"layout\s*\(\s*local_size_x\s*=\s*([^,]+),\s*local_size_y\s*=\s*(.+?)\)\s*in\s*;", text)
    try:
        local_ok = bool(local and bounded_decimal(local[1]) == 16 and bounded_decimal(local[2]) == 16)
    except Unsupported:
        local_ok = False
    if (stage != "comp" or not local_ok or compact.count(block) != 1 or compact.count(init) != 1
            or compact.count(post) != 1 or compact.count("sharedints_have_valid_texel;") != 1
            or compact.count("if(0<s_have_valid_texel){") != 1
            or len(re.findall(r"\bs_have_valid_texel\b", text)) != 4
            or len(re.findall(r"\b" + re.escape(value) + r"\b", text)) != 4
            or "float" + value + "=1.f;" not in compact or not re.search(re.escape(value + "=min(" + value + ",") + r"[A-Za-z_]\w*\);", compact)
            or re.search(r"\b(?:return|discard)\b", text)
            or not compact.index(init) < compact.index(block) < compact.index(post) < compact.index("if(0<s_have_valid_texel){")):
        raise Unsupported("WORKGROUP_EXISTENTIAL_CASE", "NV vote lowering requires the exact 16x16 counter initialization/election/sole >0 observer")
    mains = list(re.finditer(r"\bvoid\s+main\s*\(\s*\)\s*\{", text))
    if len(mains) != 1:
        raise Unsupported("WORKGROUP_EXISTENTIAL_CONTROL", "one common compute entry is required")
    start = text.index("{", mains[0].start());end = braces(text, start)
    barriers = list(re.finditer(r"\bbarrier\s*\(\s*\)\s*;", text))
    if len(barriers) != 2 or any(not start < b.start() < end or text[start:b.start()].count("{")-text[start:b.start()].count("}") != 1 for b in barriers):
        raise Unsupported("WORKGROUP_EXISTENTIAL_CONTROL", "both existing workgroup barriers must remain at common entry-body depth")
    # Match the complete operation block with lexical whitespace only. Preserve
    # every instruction outside it, including load loops, image math and barriers.
    pattern = r"\s*".join(re.escape(c) for c in block)
    match = re.search(pattern, text)
    if not match:
        raise Unsupported("WORKGROUP_EXISTENTIAL_CASE", "elected counter block is not lexically exact")
    if not start < match.start() < end or text[start:match.start()].count("{")-text[start:match.start()].count("}") != 1:
        raise Unsupported("WORKGROUP_EXISTENTIAL_CONTROL", "the reached elected counter block must be at common entry-body depth")
    for name, count in (("activeThreads",2),("firstLaneId",2),("have_valid_ao",2),("activeThreadsNV",1),("ballotThreadNV",1),("gl_ThreadInWarpNV",1)):
        if len(re.findall(r"\b"+name+r"\b", text)) != count:
            raise Unsupported("WORKGROUP_EXISTENTIAL_ALIAS", "counter election aliases or additional topology observers are unsupported")
    text = text[:match.start()] + "if(" + value + " < 1.f){atomicAdd(s_have_valid_texel,1);}" + text[match.end():]
    declarations = {"GL_ARB_shader_group_vote", "GL_ARB_shader_ballot", "GL_NV_shader_thread_group"}
    without_directives = re.sub(r"^\s*#extension[^\n]*", "", text, flags=re.M)
    if re.search(r"\b\w+(?:NV|ARB)\b", without_directives):
        raise Unsupported("WORKGROUP_EXISTENTIAL_BUILTIN", "additional vendor/ARB operation needs its own semantics")
    text = re.sub(r"^\s*#extension\s+(?:"+"|".join(sorted(declarations))+r")\s*:[^\n]*", "", text, flags=re.M)
    return text, {"version":1,"kind":"source-specific workgroup existential predicate","local_size":[16,16,1],
                  "original_observer":"s_have_valid_texel > 0","internal_numeric_count_preserved":False,
                  "boolean_observer_preserved":True,"maximum_count":256,"overflow_possible":False,
                  "original_common_barriers_preserved":2,"early_return_or_discard":False,
                  "subgroup_size_assumed":None,"lane_order_assumed":None,"generic_nv_emulation":False,
                  "unused_extension_declarations":["GL_ARB_shader_group_vote","GL_ARB_shader_ballot"],
                  "execution_tested":False}


def lower_original_ubo_wind_token(text: str,stage: str) -> tuple[str,dict | None]:
    constructors=list(re.finditer(r"\bsampler2D\s*\(\s*g_wind_perturbation_map_handle\s*\)",text))
    if not constructors:return text,None
    block=re.search(r"layout\s*\(\s*std140\s*,\s*binding\s*=\s*1\s*\)\s*uniform\s+PerShadow\s*\{",text)
    # Any other shape of this consumer is not this fixed-slot contract: it is
    # left unchanged for the general full64 handle table.
    if stage!="vert" or len(constructors)!=1 or not block or len(re.findall(r"\bg_wind_perturbation_map_handle\b",text))!=2:
        return text,None
    opening=text.index("{",block.start());ending=braces(text,opening)
    if re.sub(r"\s+","",text[opening+1:ending])!="vec4g_projection_view[4];vec4g_wind_perturbations[2];uint64_tg_wind_perturbation_map_handle;":
        return text,None
    constructor=constructors[0]
    if not re.search(r"\btextureLod\s*\(\s*$",text[max(0,constructor.start()-64):constructor.start()]):
        return text,None
    name="FgoOriginalUboWindSampler"
    if re.search(r"\b"+name+r"\b",text):
        raise Unsupported("ORIGINAL_UBO_TOKEN_CASE", "private sampler name collides with original source")
    text=text[:constructor.start()]+name+text[constructor.end():]
    return text,{"version":1,"stage":"vert","original_gl_ubo_binding":1,"original_token_offset":96,
                 "token_bytes":8,"original_block_span":112,"source_set":0,"source_binding":1,
                 "consumer_set":2,"consumer_binding":97,"consumer_slot":0,"descriptor_count":1,
                 "original_field":"g_wind_perturbation_map_handle","private_sampler":name,
                 "storage_kind":"ORIGINAL_UBO_TOKEN","full_token_required":True,"resident_sampler2D_required":True,
                 "original_object_or_address_range_required":True,"immutable_original_ubo_snapshot_required":True,
                 "texture_math_unchanged":True,"original_source_unchanged":True,"execution_route_verified":False}


def verify_original_ubo_wind_token(metadata: dict,layout: dict,optimized: bool = False) -> dict | None:
    proof=metadata.get("original_ubo_token")
    if not proof:return None
    bindings=[b for b in layout["descriptor_bindings"]if b["set"]==0 and b["binding"]==1 and b["storage_class"]==2]
    pointer=layout["types"].get(str(bindings[0]["type_id"]),{})if len(bindings)==1 else {}
    blocks=[r for r in layout["records"]if pointer.get("opcode")==32 and r["id"]==pointer["operands"][1]]
    expected_names=["g_projection_view","g_wind_perturbations","g_wind_perturbation_map_handle"]
    if len(blocks)!=1 or blocks[0]["name"]!="PerShadow":
        raise Unsupported("ORIGINAL_UBO_TOKEN_LAYOUT", "actual source descriptor must point to the PerShadow storage record")
    members=blocks[0]["members"];names=[m["name"]for m in members]
    if (names!=expected_names if not optimized else names not in (expected_names,expected_names[:2])):
        raise Unsupported("ORIGINAL_UBO_TOKEN_LAYOUT", "only the unchanged original token field may become GPU-inactive")
    offsets=[0,64,96];shapes=[("float",4,4,64),("float",4,4,32),("uint",8,1,8)]
    for member in members:
        at=expected_names.index(member["name"]);shape=uniform_type_shape(layout,member["type_id"])
        if (member["offset"]!=offsets[at] or member["matrix_stride"]is not None or member["row_major"] or
                (shape["scalar_kind"],shape["scalar_bytes"],shape["components"],shape["bytes"])!=shapes[at]):
            raise Unsupported("ORIGINAL_UBO_TOKEN_LAYOUT", "original uint64 offset/span or preceding float32 arrays changed")
    descriptors=descriptor_contract(layout,metadata.get("std140_nested_record_hoist"))
    source=[d for d in descriptors if d["set"]==0 and d["binding"]==1]
    consumer=[d for d in descriptors if d["set"]==2 and d["binding"]==97]
    native_bytes=112 if len(members)==3 else 96
    if (len(source)!=1 or source[0]["vk_type"]!=6 or source[0]["count"]!=1 or source[0]["minimum_bytes"]!=native_bytes or
            len(consumer)!=1 or consumer[0]["vk_type"]!=1 or consumer[0]["count"]!=1 or
            consumer[0].get("sampled_image")!={"dimension":1,"arrayed":0,"multisampled":0,"depth":0,"scalar_kind":"float","scalar_bytes":4}):
        raise Unsupported("ORIGINAL_UBO_TOKEN_LAYOUT", "native UBO extent and single nonshadow float32 sampler2D must match the original token contract")
    return {"native_source_descriptor_bytes":native_bytes,"token_field_retained_in_native_layout":len(members)==3,"native_token_load_generated":False,
            "inactive_fields":[]if len(members)==3 else [expected_names[2]],"original_cpu_token_offset":96,"original_cpu_token_bytes":8,"original_cpu_block_span":112}


def hoist_per_draw_record(text: str, stage: str) -> tuple[str, dict | None]:
    anonymous=list(re.finditer(r"\bstruct\s*\{",text))
    if not anonymous:
        return text,None
    header=re.search(r"layout\s*\(\s*std140\s*,\s*binding\s*=\s*0\s*\)\s*uniform\s+PerDraw\s*\{",text)
    if stage!="vert" or not header or len(anonymous)!=1 or not re.search(r"\bgl_DrawIDARB\b",text):
        raise Unsupported("PER_DRAW_NESTED_RECORD", "only the reached std140 PerDraw draw-index array record is proved")
    opening=text.index("{",header.start());ending=braces(text,opening)
    record=anonymous[0];record_open=text.index("{",record.start());record_end=braces(text,record_open)
    if not opening<record.start()<record_end<ending or text[opening+1:record.start()].strip():
        raise Unsupported("PER_DRAW_NESTED_RECORD", "anonymous record must be the sole PerDraw block member")
    if not re.fullmatch(r"\s*g_draws\s*\[\s*512\s*\]\s*;\s*",text[record_end+1:ending]):
        raise Unsupported("PER_DRAW_NESTED_RECORD", "the reached record must retain a literal512-element g_draws array")
    fields=text[record_open+1:record_end]
    compact=re.sub(r"\s+","",fields)
    transform_count=3;fourth_row_consumer=False
    if compact=="vec4m_transform[4];vec4m_texcoord_transforms[2];vec4m_dissolve_protect_sphere;uint64_tm_opacity_map;vec2m_dissolve_noise_texcoord_scale;":
        transform_count=4
        # The record layout follows from its declaration alone and is checked
        # against the compiler; which rows a stage reads does not change it.
        fourth_row_consumer=bool(re.search(r"gl_Position\s*\.\s*w\s*=\s*dot\s*\(\s*g_draws\s*\[\s*gl_DrawIDARB\s*\]\s*\.\s*m_transform\s*\[\s*3\s*\]\s*,\s*a_position\s*\)\s*;",text))
    elif compact!="vec4m_transform[3];vec4m_texcoord_transforms[2];vec4m_dissolve_protect_sphere;uint64_tm_opacity_map;vec2m_dissolve_noise_texcoord_scale;":
        raise Unsupported("PER_DRAW_NESTED_RECORD", "only the reached three/four-transform primitive std140 records are proved")
    name="FgoPerDraw_"+hashlib.sha256(text.encode("utf-8")).hexdigest()[:16]
    if re.search(r"\b"+name+r"\b",text):
        raise Unsupported("PER_DRAW_NESTED_RECORD", "private hoisted record name collides with source")
    replacement="struct "+name+" {"+fields+"};\n"+text[header.start():opening+1]+"\n"+name+" g_draws[512];\n}"
    text=text[:header.start()]+replacement+text[ending+1:]
    first_bytes=16*transform_count;stride=first_bytes+64
    return text,{"version":1,"private_record":name,"block":"PerDraw","member":"g_draws","array_elements":512,
                 "transform_count":transform_count,"fourth_position_w_consumer_proved":fourth_row_consumer,
                 "std140_alignment":16,"array_stride":stride,"block_bytes":512*stride,
                 "field_offsets":[0,first_bytes,first_bytes+32,first_bytes+48,first_bytes+56],"field_bytes":[first_bytes,32,16,8,8],
                 "field_names":["m_transform","m_texcoord_transforms","m_dissolve_protect_sphere","m_opacity_map","m_dissolve_noise_texcoord_scale"],
                 "field_declarations_unchanged":True,"original_source_unchanged":True,"generic_nested_records_supported":False}


def verify_per_draw_record(metadata: dict, layout: dict, allow_inactive_fields: bool = False) -> list[str]:
    proof=metadata.get("std140_nested_record_hoist")
    if not proof:return []
    # Resolve the storage type through the actual descriptor. Logical and
    # storage structs may share a source name; names alone are not an ABI link.
    bindings=[b for b in layout["descriptor_bindings"]if b["set"]==0 and b["binding"]==0 and b["storage_class"]==2]
    pointer=layout["types"].get(str(bindings[0]["type_id"]),{})if len(bindings)==1 else {}
    blocks=[r for r in layout["records"]if pointer.get("opcode")==32 and r["id"]==pointer["operands"][1]]
    if len(blocks)!=1 or blocks[0]["name"]!="PerDraw" or len(blocks[0]["members"])!=1:
        raise Unsupported("PER_DRAW_LAYOUT_REFLECTION", "actual descriptor must point to the sole PerDraw array block")
    array_member=blocks[0]["members"][0];array=layout["types"].get(str(array_member["type_id"]),{})
    records=[r for r in layout["records"]if array.get("opcode")==28 and r["id"]==array["operands"][0]]
    if len(records)!=1 or records[0]["name"]!=proof["private_record"]:
        raise Unsupported("PER_DRAW_LAYOUT_REFLECTION", "actual descriptor array must point to the hoisted storage record")
    active_names=[m["name"]for m in records[0]["members"]]
    if (not active_names or len(set(active_names))!=len(active_names) or
            (not allow_inactive_fields and active_names!=proof["field_names"]) or
            any(name not in proof["field_names"]for name in active_names)):
        raise Unsupported("PER_DRAW_LAYOUT_REFLECTION", "full baseline fields or surviving optimized field identities differ")
    for member in records[0]["members"]:
        i=proof["field_names"].index(member["name"])
        if member["name"]!=proof["field_names"][i] or member["offset"]!=proof["field_offsets"][i] or member["matrix_stride"]is not None or member["row_major"]:
            raise Unsupported("PER_DRAW_LAYOUT_REFLECTION", "compiler field offsets/qualifiers differ from the source-derived std140 contract")
        shape=uniform_type_shape(layout,member["type_id"])
        expected=[("float",4,4,proof["field_bytes"][0]),("float",4,4,32),("float",4,4,16),("uint",8,1,8),("float",4,2,8)][i]
        if (shape["scalar_kind"],shape["scalar_bytes"],shape["components"],shape["bytes"])!=expected:
            raise Unsupported("PER_DRAW_LAYOUT_REFLECTION", "compiler field type/extent differs from the primitive std140 record")
    strides=[a["stride"]for a in layout["array_strides"]if a["type_id"]==array_member["type_id"]]
    if (array_member["name"]!="g_draws" or array_member["offset"]!=0 or array.get("opcode")!=28 or
            array["operands"][0]!=records[0]["id"] or layout["constants"].get(str(array["operands"][1]))!=512 or strides!=[proof["array_stride"]]):
        raise Unsupported("PER_DRAW_LAYOUT_REFLECTION", "compiler array count/offset/stride differs from the proved PerDraw block")
    descriptors=[d for d in descriptor_contract(layout,proof)if d["set"]==0 and d["binding"]==0]
    if len(descriptors)!=1 or descriptors[0]["vk_type"]!=6 or descriptors[0]["count"]!=1 or descriptors[0]["minimum_bytes"]!=proof["block_bytes"]:
        raise Unsupported("PER_DRAW_LAYOUT_REFLECTION", "actual descriptor extent must retain the source-proved PerDraw size")
    return active_names


def rename_flat_sampler_member(text: str, stage: str) -> tuple[str,list[dict]]:
    if not re.search(r"\bflat\s+uint64_t\s+sampler\s*;",text):return text,[]
    blocks=list(re.finditer(r"\b(in|out)\s+VertexData\s*\{",text))
    if len(blocks)!=1 or stage not in ("vert","frag") or blocks[0][1]!=("out"if stage=="vert"else"in"):
        raise Unsupported("FLAT_TOKEN_MEMBER", "only the reached VertexData uint64 VS output/FS input is proved")
    block=blocks[0];opening=text.index("{",block.start());ending=braces(text,opening)
    fields=text[opening+1:ending]
    # Any member list is accepted: only the reserved member word changes, and
    # the compiled interface is checked afterwards to still carry the member
    # as one flat unsigned 64-bit scalar at its own location.
    if len(re.findall(r"\bflat\s+uint64_t\s+sampler\s*;",fields))!=1 or "{" in fields:
        raise Unsupported("FLAT_TOKEN_MEMBER", "exactly one flat scalar uint64 sampler member of a plain interface block is required")
    instance=re.match(r"\s*([A-Za-z_]\w*)\s*;",text[ending+1:])
    if not instance:raise Unsupported("FLAT_TOKEN_MEMBER", "one scalar interface block instance is required")
    name=instance[1];compiled="FgoFlatSamplerToken"
    if re.search(r"\b"+compiled+r"\b",text):raise Unsupported("FLAT_TOKEN_MEMBER", "private member name collides with source")
    accesses=list(re.finditer(r"\b"+re.escape(name)+r"\s*\.\s*sampler\b",text))
    if not accesses or len(re.findall(r"\bsampler\b",text))!=1+len(accesses):
        raise Unsupported("FLAT_TOKEN_MEMBER", "unproved member aliases or additional reserved-identifier uses are unsupported")
    declaration=re.search(r"\bflat\s+uint64_t\s+(sampler)\s*;",fields)
    replacements=[(opening+1+declaration.start(1),opening+1+declaration.end(1),compiled)]
    for access in accesses:
        token=re.search(r"\bsampler\b",access[0]);replacements.append((access.start()+token.start(),access.start()+token.end(),compiled))
    for start,end,value in sorted(replacements,reverse=True):text=text[:start]+value+text[end:]
    return text,[{"version":1,"block":"VertexData","instance":name,"original_member":"sampler","compiled_member":compiled,
                  "original_interface_identity":"VertexData.sampler","stage":stage,"scalar_kind":"uint","scalar_bytes":8,
                  "components":1,"flat":True,"type_or_value_conversion":False,"token_interpretation_added":False}]


def translate(active_text: str, stage: str) -> tuple[str, dict]:
    if stage not in STAGES:
        raise Unsupported("STAGE", "unrecognized shader stage")
    text = clean_comments(active_text)
    text,terminal_empty_removed=normalize_terminal_main_semicolon(text)
    if re.search(r"^\s*#\s*(?:if|else|elif|endif|define|include)\b", text, re.M):
        raise Unsupported("PREPROCESS_REQUIRED", "translation requires compiler-preprocessed active declarations")
    text, interface_renames=rename_flat_sampler_member(text,stage)
    versions = list(re.finditer(r"^\s*#version\s+(\d+)[^\n]*", text, re.M))
    if len(versions) != 1 or int(versions[0][1]) not in (430, 440, 450):
        raise Unsupported("VERSION", "only captured desktop GLSL 430/440/450 is supported")
    text, workgroup_existential = lower_workgroup_existential(text,stage)
    extensions = re.findall(r"^\s*#extension\s+(\w+)\s*:\s*(\w+)", text, re.M)
    allowed = {"GL_NV_gpu_shader5", "GL_NV_shader_buffer_load", "GL_ARB_gpu_shader_int64", "GL_ARB_shader_draw_parameters"}
    unknown = [name for name, behavior in extensions if name not in allowed and behavior != "disable"]
    if unknown:
        raise Unsupported("EXTENSION", "unimplemented shader extension: " + ", ".join(unknown))
    text, packed_records, packed_contract = lower_packed_light_pointer(text, stage)
    text, query64=lower_texture64_vertex_size(text,stage)
    text, texture64 = lower_texture64_bounded(text, stage)
    text, alias64 = lower_texture64_constant_alias(text,stage)
    text, wind_ubo = lower_original_ubo_wind_token(text,stage)
    if sum(value is not None for value in (texture64,alias64,query64,wind_ubo))>1:
        raise Unsupported("TEXTURE64_MIXED_CASE","mixed token loop/alias cases are not proved")
    texture64=texture64 or alias64 or query64
    text, handle_table = lower_texture64_handle_table(text, stage)
    text, local_pointers = lower_local_pointers(text, stage)
    if re.search(r"\b[ui]?sampler\w*\s*\(\s*(?:[ui]nt64_t\s*\(|\w+)", text):
        raise Unsupported("TEXTURE64_DESCRIPTOR_ABI", "sampler constructor needs proven descriptor-handle consumer and backing array")
    if re.search(r"\bpackPtr\s*\(|\(\s*(?:const\s+)?\w+\s*\*\s*\)", text):
        raise Unsupported("POINTER_CAST_ABI", "pointer casts/packed address conversion need an evidenced conversion")
    base_instance_query=bool(query64 and re.search(r"\bgl_BaseInstanceARB\b",text))
    draw_id=bool(re.search(r"\bgl_DrawIDARB\b",text))
    if draw_id and (stage!="vert" or not re.search(r"#extension\s+GL_ARB_shader_draw_parameters\s*:\s*(?:enable|require)\b",text)):
        raise Unsupported("DRAW_INDEX_ABI", "the reached DrawIDARB contract requires a vertex stage and captured draw-parameters extension")
    unsupported_draw=re.findall(r"\bgl_(?:BaseVertex|BaseInstance|DrawID)(?:ARB)?\b",text)
    if any(not ((value=="gl_BaseInstanceARB" and base_instance_query) or (value=="gl_DrawIDARB" and draw_id)) for value in unsupported_draw):
        raise Unsupported("DRAW_INDEX_ABI", "base-instance/draw-index conversion requires draw contract evidence")
    instance_id = bool(re.search(r"\bgl_InstanceID\b", text))
    if instance_id and stage != "vert":
        raise Unsupported("DRAW_INDEX_STAGE", "the proved instance-ID conversion applies only to vertex stages")
    text,per_draw_hoist=hoist_per_draw_record(text,stage)
    text = re.sub(r"^\s*#extension[^\n]*", "", text, flags=re.M)
    text = re.sub(r"^\s*#version[^\n]*", "#version 450", text, count=1, flags=re.M)
    text, resource_mappings = map_resource_bindings(text)
    if wind_ubo:
        text=text.replace("#version 450","#version 450\nlayout(set=2,binding=97) uniform sampler2D FgoOriginalUboWindSampler;",1)
    if texture64:
        text = text.replace("#version 450", "#version 450\nlayout(set=2,binding=96) uniform sampler2D FgoTexture64Samplers["+str(texture64["descriptor_count"])+"];",1)
    if handle_table:
        text = text.replace("#version 450", "#version 450\n" + handle_table_preamble(handle_table), 1)
        text = text.replace("#version 450", "#version 450\n#extension GL_EXT_nonuniform_qualifier : require", 1)
    pointer_pattern = re.compile(r"\b(?:(const)\s+)?([A-Za-z_]\w*)\s*\*\s*([A-Za-z_]\w*)\s*;")
    declared_types = set(re.findall(r"\bstruct\s+([A-Za-z_]\w*)", text)) | set(SCALARS)
    pointers = [m for m in pointer_pattern.finditer(text) if m[2] in declared_types]
    records, pointer_variables = {}, []
    # Only declarations directly inside uniform blocks are approved. Local
    # pointers, pointer parameters and pointer-to-pointer forms are rejected.
    blocks = []
    for block in re.finditer(r"\buniform\s+(\w+)\s*\{", text):
        start = text.index("{", block.start())
        end = braces(text, start)
        blocks.append((start, end, block[1]))
    for pointer in pointers:
        owners = [block for block in blocks if block[0] < pointer.start() < block[1]]
        if len(owners) != 1 or "{" in text[owners[0][0] + 1:pointer.start()]:
            raise Unsupported("POINTER_STORAGE", "only direct uniform-block pointer members are supported")
        if pointer[1]:
            raise Unsupported("POINTER_QUALIFIER", "const pointer member layout/qualifier is not established")
        typ, variable = pointer[2], pointer[3]
        if typ not in records:
            records[typ] = scalar_record_layout(text, typ)
        if variable in [p["name"] for p in pointer_variables]:
            raise Unsupported("POINTER_SHADOW", "duplicate pointer member names")
        pointer_variables.append({"name": variable, "type": typ, "block": owners[0][2]})
    for local in local_pointers:
        if not local["scalar_target"] and local["type"] not in records:
            records[local["type"]] = scalar_record_layout(text, local["type"])
    # Remaining stars next to known record types are not multiplication. Do
    # not silently rewrite unmatched casts, parameters or local declarations.
    for typ in records:
        if len(re.findall(r"\b" + re.escape(typ) + r"\s*\*", text)) != sum(p["type"] == typ for p in pointer_variables):
            raise Unsupported("POINTER_FORM", "unmatched pointer expression")
    insertions = []
    for typ, record in records.items():
        block = (";\nlayout(buffer_reference, std430, buffer_reference_align = " + str(record["alignment"]) +
                 ") buffer FgoRef_" + typ + " { " + typ + " elements[]; };\n")
        # Insert after original '};', preserving the original record itself.
        end = record["definition_end"]
        while end < len(text) and text[end].isspace():
            end += 1
        if end >= len(text) or text[end] != ";":
            raise Unsupported("RECORD_TRAILER", "record requires standalone declaration")
        insertions.append((end, block))
    for position, block in sorted(insertions, reverse=True):
        text = text[:position] + block + text[position + 1:]
    for pointer in pointer_variables:
        typ, variable = pointer["type"], pointer["name"]
        text = re.sub(r"\b" + re.escape(typ) + r"\s*\*\s*" + re.escape(variable) + r"\s*;",
                      "FgoRef_" + typ + " " + variable + ";", text)
        text = re.sub(r"\b" + re.escape(variable) + r"\s*\[", variable + ".elements[", text)
        # Naked uses beyond declaration and array access need new evidence.
        # The one other reached use is the member's own address value inside a
        # lowered local-pointer initialiser.
        address_uses = [local for local in local_pointers if local["address_source"].get("member") == variable]
        remaining = re.sub(r"\buint64_t\(" + re.escape(variable) + r"\)", "", text) if address_uses else text
        if re.search(r"\b" + re.escape(variable) + r"\b(?!\s*(?:;|\.elements\[))", remaining):
            raise Unsupported("POINTER_USE", "pointer use other than indexed record load/store")
    scalar_references = sorted({local["type"] for local in local_pointers if local["scalar_target"]})
    for typ in scalar_references:
        text = text.replace("#version 450", "#version 450\nlayout(buffer_reference,std430,buffer_reference_align=4) buffer FgoScalarRef_" + typ + " { " + typ + " elements[]; };", 1)
    if records or packed_records or scalar_references:
        text = text.replace("#version 450", "#version 450\n#extension GL_EXT_buffer_reference2 : require", 1)
    if packed_records:
        text = text.replace("#version 450", "#version 450\n#extension GL_ARB_gpu_shader_int64 : require", 1)
    if re.search(r"\b(?:u?int64_t|[iu]64vec\d)\b", text):
        text = text.replace("#version 450", "#version 450\n#extension GL_ARB_gpu_shader_int64 : require", 1)
    # The vendor dialect's 32-bit spellings name the ordinary 32-bit types; the
    # pinned compiler accepts the same spellings as the same types under this
    # extension. Narrower widths stay unsupported until a stage needs them.
    # C-style scalar conversions of the vendor dialect; the pinned compiler
    # implements the same conversions under its own extension name. Pointer
    # casts were rejected above and never reach this point.
    if re.search(r"\(\s*(?:u?int(?:32_t|64_t)?|float|double|bool|[iu]?vec[234])\s*\)\s*[\w(+-]", text):
        text = text.replace("#version 450", "#version 450\n#extension GL_NV_explicit_typecast : require", 1)
    # A source-defined function that shares its name with a compiler built-in
    # of an extension the stage never enabled is given a private name.
    for name in ("min3", "max3", "mid3"):
        if re.search(r"\b(?:float|[iu]?vec[234]|u?int)\s+" + name + r"\s*\([^;{)]*\)\s*\{", text):
            if re.search(r"\bFgoUser_" + name + r"\b", text):
                raise Unsupported("PRIVATE_NAME", "private function name collides with source")
            text = re.sub(r"\b" + name + r"\b", "FgoUser_" + name, text)
    explicit32 = bool(re.search(r"\b(?:u?int32_t|float32_t|[iu]32vec[234]|f32vec[234])\b", text))
    if re.search(r"\b(?:u?int(?:8|16)_t|float16_t|[iu](?:8|16)vec[234]|f16vec[234])\b", text):
        raise Unsupported("EXPLICIT_WIDTH_TYPE", "8/16-bit explicit arithmetic types have no established contract")
    if explicit32:
        text = text.replace("#version 450", "#version 450\n#extension GL_EXT_shader_explicit_arithmetic_types_int32 : require\n#extension GL_EXT_shader_explicit_arithmetic_types_float32 : require", 1)
    if re.search(r"\b\w+\s*\*\s*\w+\s*(?:;|=)", text):
        # This pattern alone can match arithmetic; require a known type.
        for typ in re.findall(r"\bstruct\s+(\w+)", text):
            if re.search(r"\b" + re.escape(typ) + r"\s*\*", text):
                raise Unsupported("POINTER_UNTRANSLATED", "untranslated record pointer")
    text = re.sub(r"\bgl_VertexID\b", "gl_VertexIndex", text)
    if instance_id or base_instance_query or draw_id:
        text = text.replace("#version 450", "#version 450\n#extension GL_ARB_shader_draw_parameters : require", 1)
    if instance_id:
        text = re.sub(r"\bgl_InstanceID\b", "(gl_InstanceIndex - gl_BaseInstanceARB)", text)
    # NV permits 'in const'; const for an in value has no observable write
    # semantics and the captured unpack/blend helpers require this spelling.
    text = re.sub(r"\bin\s+const\s+", "in ", text)
    metadata = {"stage": stage, "source_version": int(versions[0][1]),
                "terminal_main_empty_declaration_removed":terminal_empty_removed,
                "resource_mappings": resource_mappings,
                "loose_uniform_descriptor": {"set": 3, "binding": STAGES[stage], "block": "FgoGuestLoose"},
                "pointer_variables": pointer_variables,
                "pointer_records": [{k: v for k, v in record.items() if k != "definition_end"} for record in records.values()] + packed_records,
                "required_features": ["bufferDeviceAddress"] if records or packed_records or local_pointers else [],
                "local_pointers": local_pointers,
                "limits": ["program linking and uniform updates are renderer responsibilities",
                           "no texture64 descriptor substitution", "no shader execution or image equivalence claim"]}
    loose = []
    for declaration in re.finditer(r"(?:layout\s*\(((?:[^()]|\([^()]*\))*)\)\s*)?\buniform\s+([A-Za-z_]\w*)\s+([A-Za-z_]\w*)\s*(\[[^;]*\])?\s*;", text):
        qualifiers, typ, name, array = declaration.groups()
        if re.search(r"sampler|image|atomic_uint", typ):
            continue
        location = re.search(r"\blocation\s*=\s*([^,]+)", qualifiers or "")
        loose.append({"name": name, "type": typ, "gl_location": bounded_decimal(location[1],0,65535) if location else None,
                      "array_declaration": array or ""})
    metadata["loose_uniforms"] = loose
    if packed_contract:
        metadata["packed_local_pointer_contract"] = packed_contract
        metadata["required_features"].append("shaderInt64")
    if texture64:
        metadata["texture64_preflight"] = texture64
    if handle_table:
        metadata["texture64_handle_table"] = handle_table
        metadata["required_features"].append("shaderInt64")
    if instance_id:
        metadata["required_features"].append("shaderDrawParameters")
        metadata["draw_index_contract"] = {"original": "gl_InstanceID", "translated": "gl_InstanceIndex - gl_BaseInstanceARB",
                                           "meaning": "original excludes base instance; Vulkan instance index includes firstInstance",
                                           "first_instance_forced_zero": False,
                                           "limits": "base vertex and unproved original base instance remain unsupported; DrawID requires its separate execution receipt; no draw execution claim"}
    if base_instance_query:
        metadata["required_features"].append("shaderDrawParameters")
        metadata["draw_index_contract"]={"original":"gl_BaseInstanceARB","translated":"gl_BaseInstanceARB",
                                         "meaning":"actual Vulkan BaseInstance equals the original draw's firstInstance/baseInstance value",
                                         "first_instance_forced_zero":False,"limits":"only the reached vertex textureSize case; no draw execution claim"}
    if draw_id:
        if "shaderDrawParameters" not in metadata["required_features"]:
            metadata["required_features"].append("shaderDrawParameters")
        metadata["draw_id_contract"]={"version":1,"original":"gl_DrawIDARB","translated":"SPIR-V DrawIndex",
                                      "spirv_builtin":4426,"spirv_capability":4427,"draw_index_forced_zero":False,
                                      "per_draw_identity_must_be_preserved":True,"execution_route_verified":False,
                                      "limits":"direct draw loops do not establish multi-draw DrawIndex semantics; actual executors must reject until proved"}
    if re.search(r"\b(?:u?int64_t|[iu]64vec\d)\b", text):
        metadata["required_features"].append("shaderInt64")
    if any(f["kind"] == "f64" for r in records.values() for f in r["fields"]):
        metadata["required_features"].append("shaderFloat64")
    writes = [p["name"] for p in pointer_variables if re.search(r"\b" + re.escape(p["name"]) + r"\.elements\[[^;]*\]\s*(?:\.[A-Za-z_]\w*)?\s*=(?!=)", text)]
    metadata["pointer_write_members"] = writes
    if writes and stage == "vert":
        metadata["required_features"].append("vertexPipelineStoresAndAtomics")
    if writes and stage == "frag":
        metadata["required_features"].append("fragmentStoresAndAtomics")
    if workgroup_existential:
        metadata["workgroup_existential_lowering"] = workgroup_existential
    if per_draw_hoist:
        metadata["std140_nested_record_hoist"] = per_draw_hoist
    if wind_ubo:
        metadata["original_ubo_token"] = wind_ubo
    if interface_renames:
        metadata["interface_member_renames"] = interface_renames
    return text, metadata


def spirv_layout(data: bytes) -> dict:
    if len(data) < 20 or len(data) % 4:
        raise Unsupported("SPIRV_HEADER", "invalid SPIR-V length")
    words = struct.unpack("<" + "I" * (len(data) // 4), data)
    if words[0] != 0x07230203:
        raise Unsupported("SPIRV_HEADER", "invalid SPIR-V magic")
    names, members, decorations, member_decorations, types, variables, constants = {}, {}, {}, {}, {}, {}, {}
    caps, pointer_results, stores, modes, image_writes, i = [], {}, [], [], 0, 5
    models = []
    def string(values):
        raw = struct.pack("<" + "I" * len(values), *values)
        return raw.split(b"\0", 1)[0].decode("utf-8", "strict")
    while i < len(words):
        count, op = words[i] >> 16, words[i] & 65535
        if not count or i + count > len(words):
            raise Unsupported("SPIRV_INSTRUCTION", "malformed SPIR-V instruction")
        a = words[i + 1:i + count]
        if op == 5: names[a[0]] = string(a[1:])
        elif op == 6: members[(a[0], a[1])] = string(a[2:])
        elif op == 17: caps.append(a[0])
        elif op == 15: models.append(a[0])
        elif op in (16, 331): modes.append({"opcode": op, "entry": a[0], "mode": a[1], "values": list(a[2:])})
        elif op == 71: decorations.setdefault(a[0], {})[a[1]] = list(a[2:])
        elif op == 72: member_decorations.setdefault((a[0], a[1]), {})[a[2]] = list(a[3:])
        elif op in (20, 21, 22, 23, 24, 25, 26, 27, 28, 29, 30, 32): types[a[0]] = {"opcode": op, "operands": list(a[1:])}
        elif op == 43: constants[a[1]] = a[2] if len(a) == 3 else list(a[2:])
        elif op == 59: variables[a[1]] = (a[0], a[2])
        if op in (55, 59, 61, 65, 66, 67, 70, 83, 120, 124, 245) and len(a) >= 2:
            pointer_results[a[1]] = a[0]
        if op in (62, 63) and a:
            stores.append(a[0])
        if op == 99:
            image_writes += 1
        i += count
    records = []
    for ident, definition in types.items():
        if definition["opcode"] != 30: continue
        fields = []
        for index, typ in enumerate(definition["operands"]):
            dec = member_decorations.get((ident, index), {})
            fields.append({"name": members.get((ident, index), ""), "type_id": typ,
                           "offset": dec.get(35, [None])[0], "matrix_stride": dec.get(7, [None])[0],
                           "row_major": 4 in dec, "location": dec.get(30, [None])[0], "builtin": dec.get(11, [None])[0],
                           "flat": 14 in dec, "no_perspective": 13 in dec, "component": dec.get(31, [0])[0], "index": dec.get(32, [0])[0]})
        records.append({"id": ident, "name": names.get(ident, ""), "members": fields})
    bindings = []
    for ident, (typ, storage) in variables.items():
        dec = decorations.get(ident, {})
        if 33 in dec and 34 in dec:
            bindings.append({"name": names.get(ident, ""), "type_id": typ, "storage_class": storage,
                             "set": dec[34][0], "binding": dec[33][0]})
    interfaces = []
    for ident, (typ, storage) in variables.items():
        dec = decorations.get(ident, {})
        if storage in (1, 3):
            pointee = types.get(typ, {}).get("operands", [None, None])[1]
            patch = 15 in dec or any(15 in member_decorations.get((pointee, index), {}) for index in range(len(types.get(pointee, {}).get("operands", []))) if types.get(pointee, {}).get("opcode") == 30)
            interfaces.append({"name": names.get(ident, ""), "type_id": typ, "storage_class": storage, "patch": patch,
                               "location": dec.get(30, [None])[0], "builtin": dec.get(11, [None])[0],
                               "flat": 14 in dec, "no_perspective": 13 in dec, "component": dec.get(31, [0])[0], "index": dec.get(32, [0])[0]})
    physical_stores = [ident for ident in stores if types.get(pointer_results.get(ident), {}).get("opcode") == 32 and
                       types[pointer_results[ident]]["operands"][0] == 5349]
    storage_stores = [ident for ident in stores if types.get(pointer_results.get(ident), {}).get("opcode") == 32 and
                      types[pointer_results[ident]]["operands"][0] in (12, 5349)]
    return {"capabilities": caps, "records": records, "descriptor_bindings": bindings, "interfaces": interfaces,
            "execution_model": models[0] if len(models) == 1 else None,
            "execution_modes": modes, "workgroup_variable_count": sum(storage == 4 for _, storage in variables.values()),
            "workgroup_variables": [{"name":names.get(ident,""),"type_id":typ} for ident,(typ,storage) in variables.items() if storage==4],
            "storage_image_write_count": image_writes,
            "physical_storage_buffer_store_count": len(physical_stores),
            "storage_buffer_store_count": len(storage_stores),
            "types": {str(k): v for k, v in types.items()}, "constants": {str(k): v for k, v in constants.items()},
            "array_strides": [{"type_id": ident, "stride": dec[6][0], "element_type_id": types[ident]["operands"][0]}
                              for ident, dec in decorations.items() if 6 in dec and ident in types]}


def uniform_reflection(metadata: dict, layout: dict) -> None:
    blocks = [r for r in layout["records"] if r["name"] == "FgoGuestLoose"]
    for uniform in metadata["loose_uniforms"]:
        members = [m for block in blocks for m in block["members"] if m["name"] == uniform["name"]]
        if not members:
            uniform["active"] = False
            continue
        if len(members) != 1 or members[0]["offset"] is None:
            raise Unsupported("LOOSE_UNIFORM_REFLECTION", "ambiguous compiler loose-uniform member offset")
        member = members[0]
        uniform.update(active=True, offset=member["offset"], type_id=member["type_id"], matrix_stride=member["matrix_stride"])
        uniform["row_major"] = member["row_major"]
        uniform["array_stride"] = next((a["stride"] for a in layout["array_strides"] if a["type_id"] == member["type_id"]), None)
        definition = layout["types"].get(str(member["type_id"]), {})
        uniform["array_elements"] = layout["constants"].get(str(definition.get("operands", [0, 0])[1])) if definition.get("opcode") == 28 else None
        uniform.update(uniform_type_shape(layout, member["type_id"], member["matrix_stride"], member["row_major"]))
    active = [u for u in metadata["loose_uniforms"] if u.get("active")]
    end = max((u["offset"] + u["bytes"] for u in active), default=0)
    metadata["loose_uniform_descriptor"]["bytes"] = (end + 15) // 16 * 16
    metadata["loose_uniform_locations_explicit"] = all(u["gl_location"] is not None for u in active)


def uniform_type_shape(layout: dict, ident: int, matrix_stride: int | None = None, row_major: bool = False) -> dict:
    definition = layout["types"].get(str(ident), {})
    op, operands = definition.get("opcode"), definition.get("operands", [])
    if op in (20, 21, 22):
        width = 4 if op == 20 else operands[0] // 8
        if width not in (1, 2, 4, 8):
            raise Unsupported("UNIFORM_SCALAR_WIDTH", "unknown loose-uniform scalar width")
        kind = "bool" if op == 20 else "float" if op == 22 else "int" if operands[1] else "uint"
        return {"bytes": width, "scalar_bytes": width, "scalar_kind": kind, "components": 1, "columns": 1, "rows": 1}
    if op == 23:
        result = uniform_type_shape(layout, operands[0])
        result.update(bytes=result["scalar_bytes"] * operands[1], components=operands[1], rows=operands[1])
        return result
    if op == 24:
        result = uniform_type_shape(layout, operands[0])
        if matrix_stride is None:
            raise Unsupported("UNIFORM_MATRIX_STRIDE", "compiler omitted matrix member stride")
        result.update(columns=operands[1], components=operands[1] * result["rows"])
        result["bytes"] = matrix_stride * (result["rows"] if row_major else result["columns"])
        return result
    if op == 28:
        count = layout["constants"].get(str(operands[1]))
        stride = next((a["stride"] for a in layout["array_strides"] if a["type_id"] == ident), None)
        if not isinstance(count, int) or count < 1 or stride is None:
            raise Unsupported("UNIFORM_ARRAY_LAYOUT", "compiler omitted loose-uniform array layout")
        result = uniform_type_shape(layout, operands[0], matrix_stride, row_major)
        if "nested_array_elements" in result:
            raise Unsupported("UNIFORM_NESTED_ARRAY", "nested loose-uniform arrays require a new flattening contract")
        result.update(bytes=stride * count, nested_array_elements=count)
        return result
    raise Unsupported("UNIFORM_TYPE_LAYOUT", "loose-uniform record/opaque type has no established scalar update contract")


def descriptor_contract(layout: dict, per_draw_proof: dict | None = None) -> list[dict]:
    result = []
    for binding in layout["descriptor_bindings"]:
        pointer = layout["types"].get(str(binding["type_id"]), {})
        if pointer.get("opcode") != 32:
            raise Unsupported("DESCRIPTOR_TYPE", "descriptor variable lacks compiler pointer type")
        typ, count = pointer["operands"][1], 1
        definition = layout["types"].get(str(typ), {})
        if definition.get("opcode") == 28:
            count = layout["constants"].get(str(definition["operands"][1]))
            typ = definition["operands"][0]
            definition = layout["types"].get(str(typ), {})
        if not isinstance(count, int) or count < 1 or count > 4096:
            raise Unsupported("DESCRIPTOR_ARRAY", "descriptor array count is not established")
        op = definition.get("opcode")
        byte_count = 0
        storage_format = None
        sampled_image = None
        if binding["storage_class"] in (2, 12) and op == 30:
            descriptor_type = 6 if binding["storage_class"] == 2 else 7
            record = next(r for r in layout["records"] if r["id"] == typ)
            runtime_tail = None
            for member_index, member in enumerate(record["members"]):
                if member["offset"] is None:
                    raise Unsupported("DESCRIPTOR_BLOCK_LAYOUT", "buffer descriptor lacks member offsets")
                member_type = layout["types"].get(str(member["type_id"]), {})
                if member_type.get("opcode") == 29:
                    if descriptor_type != 7 or member_index != len(record["members"]) - 1:
                        raise Unsupported("STORAGE_RUNTIME_ARRAY", "runtime array must be the final storage-buffer member")
                    stride = next((a["stride"] for a in layout["array_strides"] if a["type_id"] == member["type_id"]), None)
                    if layout["types"].get(str(member_type["operands"][0]), {}).get("opcode") == 30:
                        # A record element: its extent is the compiled array
                        # stride, with every member offset compiler-assigned.
                        element_record = [r for r in layout["records"] if r["id"] == member_type["operands"][0]]
                        if len(element_record) != 1 or any(m["offset"] is None for m in element_record[0]["members"]) or not isinstance(stride, int):
                            raise Unsupported("STORAGE_RUNTIME_ARRAY", "runtime record element lacks compiled member offsets or stride")
                        element = {"bytes": stride, "columns": 1}
                    else:
                        element = uniform_type_shape(layout, member_type["operands"][0])
                    if element["columns"] != 1 or "nested_array_elements" in element:
                        raise Unsupported("STORAGE_RUNTIME_ARRAY", "only proved scalar/vector runtime elements are supported")
                    if not isinstance(stride, int) or stride < element["bytes"] or stride > 1048576:
                        raise Unsupported("STORAGE_RUNTIME_ARRAY", "storage runtime array lacks a valid compiled stride")
                    runtime_tail = {"offset": member["offset"], "stride": stride, "element_bytes": element["bytes"],
                                    "name": member["name"], "extent": "draw/dispatch binding must establish real range"}
                    byte_count = max(byte_count, member["offset"])
                    continue
                if member_type.get("opcode") == 32 and member_type["operands"][0] == 5349:
                    width = 8  # PhysicalStorageBuffer64 address, not host pointer.
                elif member_type.get("opcode")==28 and layout["types"].get(str(member_type["operands"][0]),{}).get("opcode")==30:
                    # A record array is not a loose-uniform scalar update ABI.
                    # Only the independently verified hoisted PerDraw receipt
                    # may establish this descriptor extent.
                    nested=[r for r in layout["records"]if r["id"]==member_type["operands"][0]]
                    strides=[a["stride"]for a in layout["array_strides"]if a["type_id"]==member["type_id"]]
                    if (not per_draw_proof or descriptor_type!=6 or record["name"]!="PerDraw" or binding["set"]!=0 or binding["binding"]!=0 or
                            member["name"]!="g_draws" or member["offset"]!=0 or len(record["members"])!=1 or len(nested)!=1 or
                            nested[0]["name"]!=per_draw_proof["private_record"] or layout["constants"].get(str(member_type["operands"][1]))!=512 or strides!=[per_draw_proof["array_stride"]]):
                        raise Unsupported("DESCRIPTOR_RECORD_ARRAY", "record arrays need the exact source-derived PerDraw std140 proof")
                    width=per_draw_proof["block_bytes"]
                else:
                    width = uniform_type_shape(layout, member["type_id"], member["matrix_stride"], member["row_major"])["bytes"]
                byte_count = max(byte_count, member["offset"] + width)
            if descriptor_type == 6:
                byte_count = (byte_count + 15) // 16 * 16
        elif binding["storage_class"] == 0 and op in (25, 26, 27):
            if op == 26:
                descriptor_type = 0
            else:
                image = definition if op == 25 else layout["types"].get(str(definition["operands"][0]), {})
                if image.get("opcode") != 25:
                    raise Unsupported("DESCRIPTOR_IMAGE_LAYOUT", "image descriptor lacks image type")
                dimension, sampled = image["operands"][1], image["operands"][5]
                descriptor_type = (5 if sampled == 2 else 4) if dimension == 5 else 3 if sampled == 2 else 1 if op == 27 else 2
                if sampled == 2:
                    storage_format = {"spirv_image_format": image["operands"][6], "dimension": dimension,
                                      "arrayed": image["operands"][3], "multisampled": image["operands"][4],
                                      "actual_format_properties_required_before_binding": True,
                                      "extended_formats_boolean_permission_required": False}
                else:
                    scalar = uniform_type_shape(layout,image["operands"][0])
                    sampled_image = {"dimension":dimension,"arrayed":image["operands"][3],
                                     "multisampled":image["operands"][4],"depth":image["operands"][2],
                                     "scalar_kind":scalar["scalar_kind"],"scalar_bytes":scalar["scalar_bytes"]}
        else:
            raise Unsupported("DESCRIPTOR_TYPE", "descriptor type has no implemented native layout contract")
        result.append({"set": binding["set"], "binding": binding["binding"], "vk_type": descriptor_type,
                       "count": count, "minimum_bytes": byte_count, "name": binding["name"] or "_"})
        if binding["storage_class"] in (2, 12) and op == 30 and runtime_tail:
            result[-1]["runtime_array"] = runtime_tail
        if storage_format:
            result[-1]["storage_image_format"] = storage_format
        if sampled_image:
            result[-1]["sampled_image"] = sampled_image
    return result


def interface_contract(layout: dict, member_renames: list[dict] | None = None) -> list[dict]:
    result = []
    def visit(typ, location, storage, name, flat, no_perspective):
        definition = layout["types"].get(str(typ), {})
        op, args = definition.get("opcode"), definition.get("operands", [])
        if op == 32:
            return visit(args[1], location, storage, name, flat, no_perspective)
        if op == 30:
            record = next(r for r in layout["records"] if r["id"] == typ)
            used = 0
            for member in record["members"]:
                if member["builtin"] is not None:
                    continue
                if member["component"] or member["index"]:
                    raise Unsupported("INTERFACE_COMPONENT_OR_INDEX", "component packing/dual-source interface requires an explicit native contract")
                member_location = member["location"] if member["location"] is not None else None if location is None else location + used
                used += visit(member["type_id"], member_location, storage, name + "." + member["name"],
                              flat or member["flat"], no_perspective or member["no_perspective"])
            return used
        if location is None:
            raise Unsupported("INTERFACE_LOCATION", "non-builtin interface has no compiler location")
        if op == 28:
            count = layout["constants"].get(str(args[1]))
            if not isinstance(count, int) or count < 1 or count > 64:
                raise Unsupported("INTERFACE_ARRAY", "unknown or excessive interface array")
            used = 0
            for index in range(count):
                used += visit(args[0], location + used, storage, name + "_" + str(index), flat, no_perspective)
            return used
        if op == 24:
            used = 0
            for index in range(args[1]):
                used += visit(args[0], location + used, storage, name + "_col" + str(index), flat, no_perspective)
            return used
        shape = uniform_type_shape(layout, typ)
        span = (shape["scalar_bytes"] * shape["components"] + 15) // 16
        result.append({"storage": storage, "location": location, "span": span,
                       "kind": shape["scalar_kind"], "scalar_bytes": shape["scalar_bytes"], "components": shape["components"],
                       "flat": flat, "no_perspective": no_perspective, "name": name or "_"})
        return span
    # Per-vertex interfaces of tessellation and geometry stages carry one
    # outer array level (one element per patch or primitive vertex) that does
    # not consume locations: the element is the interface. Patch interfaces
    # and every other stage keep their declared type.
    model = layout.get("execution_model")
    for interface in layout["interfaces"]:
        if interface["builtin"] is None:
            if interface["component"] or interface["index"]:
                raise Unsupported("INTERFACE_COMPONENT_OR_INDEX", "component packing/dual-source interface requires an explicit native contract")
            typ, storage = interface["type_id"], interface["storage_class"]
            per_vertex = not interface.get("patch") and ((model == 1) or (model in (2, 3) and storage == 1))
            if per_vertex:
                pointer = layout["types"].get(str(typ), {})
                array = layout["types"].get(str(pointer.get("operands", [None, None])[1]), {})
                if pointer.get("opcode") != 32 or array.get("opcode") not in (28, 29):
                    raise Unsupported("INTERFACE_PER_VERTEX", "per-vertex stage interface is not an array of its element type")
                typ = array["operands"][0]
            visit(typ, interface["location"], storage, interface["name"],
                  interface["flat"], interface["no_perspective"])
    for rename in member_renames or []:
        for entry in result:
            if entry["name"]==rename["instance"]+"."+rename["compiled_member"]:
                entry["name"]=rename["instance"]+"."+rename["original_member"]
    return result


def fixed_workgroup_memory(metadata: dict, layout: dict) -> dict:
    if not metadata.get("workgroup_existential_lowering"):
        raise Unsupported("COMPUTE_WORKGROUP_MEMORY", "shared memory requires its exact reached primitive allocation proof")
    variables = layout.get("workgroup_variables", [])
    if len(variables)!=2 or {v["name"] for v in variables}!={"s_values","s_have_valid_texel"}:
        raise Unsupported("COMPUTE_WORKGROUP_MEMORY", "only the reached vec2[961] and int32 counter are proved")
    types=layout["types"];constants=layout["constants"];allocations=[]
    for variable in variables:
        pointer=types.get(str(variable["type_id"]),{})
        if pointer.get("opcode")!=32 or pointer["operands"][0]!=4:
            raise Unsupported("COMPUTE_WORKGROUP_MEMORY", "workgroup storage pointer type is invalid")
        target_id=pointer["operands"][1];target=types.get(str(target_id),{})
        if variable["name"]=="s_have_valid_texel":
            if target.get("opcode")!=21 or target["operands"]!=[32,1]:
                raise Unsupported("COMPUTE_WORKGROUP_MEMORY", "counter must remain a signed int32")
            allocations.append({"name":variable["name"],"kind":"int32","elements":1,"element_bytes":4,"bytes":4})
        else:
            # The two reached tiles: (16 + 2*7 + 1)^2 and (16 + 2*1 + 1)^2 elements.
            elements=constants.get(str(target["operands"][1]))
            if target.get("opcode")!=28 or elements not in (961,361):
                raise Unsupported("COMPUTE_WORKGROUP_MEMORY", "blur tile must remain a literal 961- or 361-element array")
            vector=types.get(str(target["operands"][0]),{})
            scalar=types.get(str(vector.get("operands",[None])[0]),{})
            if vector.get("opcode")!=23 or vector["operands"][1]!=2 or scalar.get("opcode")!=22 or scalar["operands"]!=[32]:
                raise Unsupported("COMPUTE_WORKGROUP_MEMORY", "blur tile elements must remain float32 vec2")
            strides=[a["stride"]for a in layout["array_strides"]if a["type_id"]==target_id]
            if any(value!=8 for value in strides):
                raise Unsupported("COMPUTE_WORKGROUP_MEMORY", "explicit blur tile array stride must be8")
            allocations.append({"name":variable["name"],"kind":"float32 vec2","elements":elements,"element_bytes":8,"bytes":8*elements})
    return {"version":1,"declared_bytes":sum(a["bytes"]for a in allocations),"allocations":sorted(allocations,key=lambda a:a["name"]),
            "native_limit_required":"maxComputeSharedMemorySize","native_limit_checked_here":False,
            "dispatch_tested":False,"struct_or_runtime_array_supported":False}


def write_layout_sidecar(result: dict, path: Path) -> None:
    """C-readable TSV version 1; all integers are decimal, names contain no tabs.

    READY: module-ready, actual feature set checked.
    FEATURE: required Vulkan feature name, available (or -1 if unchecked).
    BLOCK: loose uniform descriptor set, binding, allocated std140 byte count.
    LOOSE: GL location (-1 needs name assignment), location span, byte offset,
    allocated bytes, set, binding, scalar kind, scalar bytes, component count,
    columns, rows, array elements, array stride, matrix stride, row-major, name.
    Array/matrix padding is allocation layout, not arbitrary uploaded values.
    """
    lines = ["FGO_SHADER_LAYOUT\t1", f"READY\t{int(result.get('module_ready', False))}\t{int(result.get('device_features_checked', False))}",
             "STAGE\t" + result.get("stage", "unknown")]
    available = set(result.get("available_features", []))
    for feature in result.get("required_features", []):
        lines.append("FEATURE\t" + feature + "\t" + (str(int(feature in available)) if result.get("device_features_checked") else "-1"))
    descriptor = result.get("loose_uniform_descriptor", {})
    lines.append(f"BLOCK\t{descriptor.get('set', -1)}\t{descriptor.get('binding', -1)}\t{descriptor.get('bytes', 0)}")
    for entry in result.get("descriptor_contract", []):
        lines.append("DESCRIPTOR\t" + "\t".join(str(entry[k]) for k in ("set", "binding", "vk_type", "count", "minimum_bytes", "name")))
        if entry.get("sampled_image"):
            image = entry["sampled_image"]
            lines.append("SAMPLED_IMAGE\t"+"\t".join(map(str,[entry["set"],entry["binding"],image["dimension"],image["arrayed"],image["multisampled"],image["depth"],image["scalar_kind"],image["scalar_bytes"]])))
        if entry.get("runtime_array"):
            tail = entry["runtime_array"]
            lines.append("STORAGE_RUNTIME\t" + "\t".join(map(str, [entry["set"], entry["binding"], tail["offset"], tail["stride"], tail["element_bytes"], tail["name"]])))
    for mapping in result.get("resource_mappings", []):
        lines.append("RESOURCE_MAPPING\t" + "\t".join(map(str, [mapping["domain"], mapping["gl_binding"], mapping["set"], mapping["binding"], int(mapping.get("active", False)), mapping["name"]])))
    if result.get("compute_local_size"):
        lines.append("LOCAL_SIZE\t" + "\t".join(map(str, result["compute_local_size"])))
    if result.get("compute_workgroup_memory"):
        lines.append("WORKGROUP_MEMORY\t1\t"+str(result["compute_workgroup_memory"]["declared_bytes"]))
    if result.get("vertex_clip_depth_variant",{}).get("descriptor_uniform_io_contract_identical"):
        lines.append("VERTEX_CLIP_DEPTH\t1\t37726\t37727")
    if result.get("draw_id_contract",{}).get("compiled_builtin_verified"):
        lines.append("DRAW_ID_ABI\t1\t4426")
    if result.get("original_ubo_token",{}).get("baseline_token_layout_verified") and result["original_ubo_token"].get("compiled_consumer_layout_verified"):
        lines.append("ORIGINAL_UBO_TOKEN\t1\t1\t96\t8\t112\t0\t1\t2\t97\t0")
    if result.get("texture64_handle_table"):
        table = result["texture64_handle_table"]
        lines.append("HANDLE_TABLE\t%d\t%d\t%d\t%d" % (table["version"], table["descriptor_set"], table["key_binding"], table["slots"]))
    for storage in result.get("host_token_storage",[]):
        lines.append("HOST_TOKEN_STORAGE\t1\t0\t1\t16\t16\tfloat\t4\t4\tg_constants")
    if result.get("texture64_preflight"):
        token = result["texture64_preflight"]
        for element in range(token["array_elements"]):
            version=2 if token.get("host_only_storage")else 1
            native="4294967295\t4294967295" if version==2 else "3\t1"
            lines.append("TEXTURE64_PREFLIGHT\t"+str(version)+"\t0\t"+str(element)+"\t"+str(token["uniform_offset"]+16*element)+"\t8\t16\t"+native+"\t2\t96\t"+str(element))
    for entry in result.get("interface_contract", []):
        lines.append("IO\t" + "\t".join(str(int(entry[k])) if isinstance(entry[k], bool) else str(entry[k]) for k in
                                       ("storage", "location", "span", "kind", "scalar_bytes", "components", "flat", "no_perspective", "name")))
    for uniform in result.get("loose_uniforms", []):
        if not uniform.get("active") or "bytes" not in uniform:
            continue
        if not re.fullmatch(r"[A-Za-z_]\w*", uniform["name"]):
            raise Unsupported("UNIFORM_SIDECAR_NAME", "uniform name cannot be serialized to the C sidecar")
        fields = [uniform["gl_location"] if uniform["gl_location"] is not None else -1,
                  uniform.get("array_elements") or 1, uniform["offset"], uniform["bytes"],
                  descriptor["set"], descriptor["binding"], uniform["scalar_kind"], uniform["scalar_bytes"],
                  uniform["components"], uniform["columns"], uniform["rows"], uniform.get("array_elements") or 1,
                  uniform.get("array_stride") or 0, uniform.get("matrix_stride") or 0,
                  int(uniform.get("row_major", False)), uniform["name"]]
        lines.append("LOOSE\t" + "\t".join(map(str, fields)))
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text("\n".join(lines) + "\n", encoding="utf-8")


def verify_pointer_layout(metadata: dict, layout: dict) -> None:
    for expected in metadata["pointer_records"]:
        candidates = [r for r in layout["records"] if r["name"] == expected["type"] and
                      all(m["offset"] is not None for m in r["members"])]
        matching = [r for r in candidates if len(r["members"]) == len(expected["fields"]) and
                    all(a["name"] == b["name"] and a["offset"] == b["offset"] for a, b in zip(r["members"], expected["fields"]))]
        if not matching:
            raise Unsupported("POINTER_LAYOUT_REFLECTION", "compiler pointer target member offsets disagree with proved layout")
        ids = {r["id"] for r in matching}
        strides = [a["stride"] for a in layout["array_strides"] if a["element_type_id"] in ids]
        if not strides or any(s != expected["stride"] for s in strides):
            raise Unsupported("POINTER_LAYOUT_REFLECTION", "compiler pointer target array stride disagrees with proved layout")


def verify_optimized_layout(before: dict, after: dict, per_draw_proof: dict | None = None) -> dict:
    """Optimization may remove declarations, but cannot repack surviving data.

    SPIR-V IDs change between compilations. Compare named members and recursive
    scalar/aggregate shapes, including every reflected array and matrix stride.
    """
    def shape(layout, ident, seen=()):
        typ = layout["types"].get(str(ident), {})
        op, args = typ.get("opcode"), typ.get("operands", [])
        if ident in seen:
            raise Unsupported("OPTIMIZATION_LAYOUT_CYCLE", "unexpected recursive non-pointer data type")
        if op in (20, 21, 22):
            return (op, tuple(args))
        if op in (23, 24):
            return (op, shape(layout, args[0], seen + (ident,)), args[1])
        if op in (28, 29):
            stride = next((a["stride"] for a in layout["array_strides"] if a["type_id"] == ident), None)
            count = layout["constants"].get(str(args[1])) if op == 28 else "runtime"
            return (op, shape(layout, args[0], seen + (ident,)), count, stride)
        if op == 32:
            target = next((r["name"] for r in layout["records"] if r["id"] == args[1]), None)
            return (op, args[0], target)  # Physical address shape; target checked separately.
        if op == 30:
            record = next(r for r in layout["records"] if r["id"] == ident)
            return (op, tuple(member(layout, m, seen + (ident,)) for m in record["members"]))
        raise Unsupported("OPTIMIZATION_LAYOUT_TYPE", "unproved buffer data type during optimizer layout comparison")

    def member(layout, value, seen=()):
        return (value["name"], value["offset"], value["matrix_stride"], value["row_major"],
                shape(layout, value["type_id"], seen))

    # The reached PerDraw array can lose unused fields while retaining its
    # explicit stride. Require the full original storage graph and every
    # surviving field/array bound through the dedicated proof, rather than
    # equating a deleted logical type with a repacked storage object.
    if per_draw_proof:
        verify_per_draw_record({"std140_nested_record_hoist":per_draw_proof},before)
        verify_per_draw_record({"std140_nested_record_hoist":per_draw_proof},after,allow_inactive_fields=True)
    checked = []
    for record in after["records"]:
        if not any(m["offset"] is not None for m in record["members"]):
            continue
        if per_draw_proof and record["name"]=="PerDraw":
            checked.append(record["name"]);continue
        candidates = [r for r in before["records"] if r["name"] == record["name"] and
                      all(m["offset"] is not None for m in r["members"])]
        optimized = [member(after, m) for m in record["members"]]
        if not any(all(value in [member(before, m) for m in candidate["members"]] for value in optimized)
                   for candidate in candidates):
            raise Unsupported("OPTIMIZATION_LAYOUT_CHANGED", "optimizer changed buffer member offset, type or stride: " + record["name"])
        checked.append(record["name"])
    return {"engine": "pinned glslang -Os", "surviving_buffer_layouts_verified": checked,
            "unoptimized_interface_count": len(before["interfaces"]),
            "optimized_interface_count": len(after["interfaces"])}


def program_fragment_variant(text: str, original_layout: dict, producer_metadata: Path) -> tuple[str, dict]:
    """Narrow link-time case: vec2 producer, vec4 consumer reading only .xy.

    The original module remains untouched. The caller must give this new module
    program ownership; it cannot become the shared fragment shader's module.
    """
    path = producer_metadata.resolve()
    if not path.is_relative_to((ROOT / "build").resolve()):
        raise Unsupported("LINK_PRODUCER_PATH", "producer metadata must remain in owned private build")
    producer = json.loads(path.read_text(encoding="utf-8"))
    if producer.get("stage") != "vert" or not producer.get("module_ready"):
        raise Unsupported("LINK_PRODUCER_NOT_READY", "link variant requires a compiled ready vertex module")
    binary_path = Path(producer.get("spirv_path", "")).resolve()
    if not binary_path.is_relative_to((ROOT / "build").resolve()):
        raise Unsupported("LINK_PRODUCER_PATH", "producer module must remain in owned private build")
    binary = binary_path.read_bytes()
    if hashlib.sha256(binary).hexdigest() != producer.get("spirv_sha256"):
        raise Unsupported("LINK_PRODUCER_HASH", "producer module differs from its actual compilation receipt")
    layout = spirv_layout(binary)
    outputs = [entry for entry in interface_contract(layout) if entry["storage"] == 3]
    inputs = [entry for entry in interface_contract(original_layout) if entry["storage"] == 1]
    declarations = list(re.finditer(r"\bin\s+(\w+)\s*\{\s*(vec4)\s+(\w+)\s*;\s*\}\s*(\w+)\s*;", text))
    if len(declarations) != 1 or len(outputs) != 1 or len(inputs) != 1:
        raise Unsupported("LINK_VARIANT_CASE", "only one matching scalar-vector interface member is proved")
    declaration = declarations[0]
    block, _, member, instance = declaration.groups()
    p, c = outputs[0], inputs[0]
    if (p["location"] != c["location"] or p["kind"] != "float" or c["kind"] != "float" or
        p["scalar_bytes"] != 4 or c["scalar_bytes"] != 4 or p["components"] != 2 or c["components"] != 4 or
        p["span"] != 1 or c["span"] != 1 or p["flat"] or c["flat"] or p["no_perspective"] or c["no_perspective"] or
        p["name"].split(".")[-1] != member or c["name"] != instance + "." + member):
        raise Unsupported("LINK_VARIANT_INTERFACE", "producer and consumer do not match the proved vec2/vec4-xy case")
    block_records = [record for record in layout["records"] if record["name"] == block and
                     len(record["members"]) == 1 and record["members"][0]["name"] == member]
    if len(block_records) != 1:
        raise Unsupported("LINK_VARIANT_BLOCK", "producer block identity differs from the consumer")
    body = text[:declaration.start()] + text[declaration.end():]
    coordinate = re.escape(instance) + r"\s*\.\s*" + re.escape(member) + r"\s*\.\s*xy\b"
    sample = re.compile(r"\btextureLod\s*\(\s*([A-Za-z_]\w*)\s*,\s*(" + coordinate + r")\s*,\s*0(?:\.0*)?f?\s*\)")
    reads = list(sample.finditer(body))
    if not reads:
        raise Unsupported("LINK_VARIANT_USE", "no proved textureLod .xy consumer")
    samplers = set(re.findall(r"\buniform\s+sampler2D\s+(\w+)\s*;", text))
    if any(read[1] not in samplers for read in reads):
        raise Unsupported("LINK_VARIANT_USE", "consumer sampler type is not proved sampler2D")
    remaining = body
    for read in reversed(reads):
        remaining = remaining[:read.start(2)] + remaining[read.end(2):]
    if re.search(r"\b" + re.escape(instance) + r"\b", remaining):
        raise Unsupported("LINK_VARIANT_USE", "whole-vector, other swizzle, alias or unproved consumer use")
    variant = text[:declaration.start(2)] + "vec2" + text[declaration.end(2):]
    return variant, {"kind": "program-specific vec4 consumer narrowed to proven vec2 .xy use",
                     "producer_metadata": str(path), "producer_spirv_sha256": producer["spirv_sha256"],
                     "producer_source_sha256": producer.get("source_sha256"),
                     "block": block, "member": member, "location": p["location"], "validated_texture_lod_reads": len(reads),
                     "shared_original_module_modified": False, "program_variant_ownership_required": True,
                     "default_or_padding_values_introduced": False}


def vertex_clip_variant(text: str, stage: str, depth: int, digest: str) -> tuple[str, dict]:
    if stage!="vert" or depth!=0x935e:
        raise Unsupported("DRAW_CLIP_VARIANT", "only vertex negative-one-to-one draw conversion is implemented")
    mains=list(re.finditer(r"\bvoid\s+main\s*\(\s*\)\s*\{",text))
    if len(mains)!=1 or len(re.findall(r"\bmain\b",text))!=1 or not re.search(r"\bgl_Position\b",text):
        raise Unsupported("DRAW_CLIP_ENTRY", "exactly one non-recursive void main writing gl_Position is required")
    name="FgoDrawClipOriginal_"+digest[:16]
    if re.search(r"\b"+name+r"\b",text):
        raise Unsupported("DRAW_CLIP_ENTRY", "hash-scoped helper name collides with original source")
    main=mains[0];ending=braces(text,text.index("{",main.start()))
    if text[ending+1:].strip():
        raise Unsupported("DRAW_CLIP_ENTRY", "the reached entry body must be the final declaration")
    header=text[main.start():main.end()]
    text=text[:main.start()]+re.sub(r"\bmain\b",name,header,count=1)+text[main.end():]
    text+="\nvoid main(){"+name+"();gl_Position.z=(gl_Position.z+gl_Position.w)*0.5;}\n"
    return text,{"version":1,"original_gl_clip_depth":0x935e,"native_clip_depth":0x935f,
                 "kind":"program-owned vertex draw variant","original_main_helper":name,
                 "conversion":"z=(z+w)*0.5","original_body_unchanged":True,"early_returns_preserved":True,
                 "original_link_module_unchanged":True,"execution_tested":False}


def clip_layout_contract(metadata: dict, layout: dict) -> dict:
    projected=copy.deepcopy(metadata);uniform_reflection(projected,layout)
    # SPIR-V result IDs are local to each compilation, never object ABI.
    uniforms=[{k:v for k,v in u.items()if k!="type_id"}for u in projected["loose_uniforms"]]
    return {"descriptors":descriptor_contract(layout,metadata.get("std140_nested_record_hoist")),"shader_io":interface_contract(layout,metadata.get("interface_member_renames")),
            "loose_descriptor":projected["loose_uniform_descriptor"],"loose_uniforms":uniforms}


def compile_source(source: Path, stage: str, output: Path, compiler: Path = COMPILER,
                   available_features: set[str] | None = None, link_producer: Path | None = None,
                   draw_clip_depth: int | None = None) -> dict:
    source, output = source.resolve(), output.resolve()
    allowed = (ROOT / "build", ROOT / "build/boot-p2")
    if not any(source.is_relative_to(p.resolve()) for p in allowed):
        raise Unsupported("SOURCE_PATH", "source must be a private project build or approved capture")
    if not output.is_relative_to((ROOT / "build").resolve()):
        raise Unsupported("OUTPUT_PATH", "shader artifacts must stay in this checkout's ignored build directory")
    compiler = compiler.resolve()
    if compiler != COMPILER.resolve():
        raise Unsupported("COMPILER_PATH", "only the approved project-local pinned glslang is accepted")
    output.mkdir(parents=True, exist_ok=True)
    raw = source.read_bytes()
    if len(raw) > 1048576:
        raise Unsupported("SOURCE_LIMIT", "shader source exceeds bounded 1 MiB input")
    digest = hashlib.sha256(raw).hexdigest()
    manifest = {"source_sha256": digest, "source_bytes": len(raw), "stage": stage, "source_path": str(source),
                "compiler_path": str(compiler), "compiler_sha256": hashlib.sha256(compiler.read_bytes()).hexdigest(),
                "compile_ok": False, "module_ready": False, "execution_tested": False,
                "device_features_checked": available_features is not None,
                "available_features": sorted(available_features or ())}
    stem = stage + "_" + digest
    try:
        raw, duplicate_else = normalise_duplicate_else(raw, stage, output, stem, compiler)
        if duplicate_else:
            manifest["duplicate_else_normalisation"] = duplicate_else
            source = output / (stem + ".else-normalised.glsl")
            source.write_bytes(raw)
        manifest["preprocessing"] = preprocessing_contract(raw, stage, output, stem, compiler)
        pre = subprocess.run([str(compiler), "-E", "-S", stage, str(source)], capture_output=True, timeout=30)
        (output / (stem + ".preprocess.log")).write_bytes(pre.stderr)
        if pre.returncode:
            raise Unsupported("PREPROCESS_FAILED", "pinned compiler rejected preprocessing; see private log")
        active = pre.stdout.decode("utf-8", "strict")
        (output / (stem + ".active.glsl")).write_text(active, encoding="utf-8")
        translated, info = translate(active, stage)
        manifest.update(info)
        transformed = output / (stem + ".vk.glsl")
        transformed.write_text(translated, encoding="utf-8")
        baseline = output / (stem + ".unoptimized.spv")
        spirv = output / (stem + ".spv")
        command = [str(compiler), "-V", "--target-env", "vulkan1.2", "-R", "--amb", "--aml",
                   "--set-default-uniform-block", "FgoGuestLoose", "3", str(STAGES[stage]), "-S", stage]
        built = subprocess.run(command + ["-o", str(baseline), str(transformed)], capture_output=True, timeout=30)
        (output / (stem + ".compile.log")).write_bytes(built.stdout + built.stderr)
        if built.returncode:
            raise Unsupported("COMPILE_FAILED", "pinned compiler rejected translated source; see private log")
        before = spirv_layout(baseline.read_bytes())
        verify_pointer_layout(manifest, before)
        verify_per_draw_record(manifest,before)
        original_wind_layout=verify_original_ubo_wind_token(manifest,before)
        if original_wind_layout:
            manifest["original_ubo_token"]["baseline_token_layout_verified"]=True
            manifest["original_ubo_token"]["baseline_source_layout"]=original_wind_layout
        original_draw_contract=None
        if draw_clip_depth is not None:
            if link_producer:
                raise Unsupported("DRAW_CLIP_VARIANT", "draw vertex conversion cannot be mixed with a fragment link variant")
            reference=output/(stem+".draw-original.spv")
            original_source=output/(stem+".draw-original.vk.glsl")
            original_source.write_text(translated,encoding="utf-8")
            reference_built=subprocess.run(command+["-Os","-o",str(reference),str(original_source)],capture_output=True,timeout=30)
            (output/(stem+".draw-original.log")).write_bytes(reference_built.stdout+reference_built.stderr)
            if reference_built.returncode:
                raise Unsupported("DRAW_CLIP_ORIGINAL_COMPILE", "original optimized vertex proof failed")
            original_draw_contract=clip_layout_contract(manifest,spirv_layout(reference.read_bytes()))
            translated,manifest["vertex_clip_depth_variant"]=vertex_clip_variant(translated,stage,draw_clip_depth,digest)
            transformed.write_text(translated,encoding="utf-8")
            manifest["vertex_clip_depth_variant"]["original_optimized_spirv_sha256"]=hashlib.sha256(reference.read_bytes()).hexdigest()
        if link_producer:
            if stage != "frag":
                raise Unsupported("LINK_VARIANT_STAGE", "program-specific variant requires a fragment consumer")
            if output == link_producer.resolve().parent:
                raise Unsupported("LINK_VARIANT_OUTPUT_SCOPE", "program variant artifacts need a separate private program directory")
            (output / (stem + ".baseline.vk.glsl")).write_text(translated, encoding="utf-8")
            translated, manifest["program_link_variant"] = program_fragment_variant(translated, before, link_producer)
            transformed.write_text(translated, encoding="utf-8")
        built = subprocess.run(command + ["-Os", "-o", str(spirv), str(transformed)], capture_output=True, timeout=30)
        (output / (stem + ".optimize.log")).write_bytes(built.stdout + built.stderr)
        if built.returncode:
            raise Unsupported("OPTIMIZE_FAILED", "pinned compiler rejected SPIR-V optimization; see private log")
        binary = spirv.read_bytes()
        layout = spirv_layout(binary)
        surviving_fields=verify_per_draw_record(manifest,layout,allow_inactive_fields=True)
        compiled_wind_layout=verify_original_ubo_wind_token(manifest,layout,optimized=True)
        if compiled_wind_layout:
            manifest["original_ubo_token"]["compiled_consumer_layout_verified"]=True
            manifest["original_ubo_token"]["compiled_source_layout"]=compiled_wind_layout
        if manifest.get("std140_nested_record_hoist"):
            manifest["std140_nested_record_hoist"]["compiled_layout_verified"]=True
            manifest["std140_nested_record_hoist"]["full_baseline_fields_verified"]=True
            manifest["std140_nested_record_hoist"]["optimized_surviving_fields"]=surviving_fields
            manifest["std140_nested_record_hoist"]["optimized_removed_inactive_fields"]=[name for name in manifest["std140_nested_record_hoist"]["field_names"]if name not in surviving_fields]
        if manifest.get("draw_id_contract"):
            inputs=[entry for entry in layout["interfaces"]if entry.get("builtin")==4426 and entry["storage_class"]==1]
            if len(inputs)!=1 or 4427 not in layout["capabilities"]:
                raise Unsupported("DRAW_ID_REFLECTION", "active DrawIndex input and DrawParameters capability must survive compilation")
            pointer=layout["types"].get(str(inputs[0]["type_id"]),{})
            scalar=layout["types"].get(str(pointer.get("operands",[0,0])[1]),{})
            if pointer.get("opcode")!=32 or pointer["operands"][0]!=1 or scalar.get("opcode")!=21 or scalar["operands"]!=[32,1]:
                raise Unsupported("DRAW_ID_REFLECTION", "DrawIndex must retain the original signed int32 builtin type")
            manifest["draw_id_contract"]["compiled_builtin_verified"]=True
        if original_draw_contract is not None:
            variant_contract=clip_layout_contract(manifest,layout)
            if original_draw_contract!=variant_contract:
                raise Unsupported("DRAW_CLIP_LAYOUT_CHANGED", "vertex draw variant changed descriptor/loose-uniform/shader-IO layout")
            manifest["vertex_clip_depth_variant"].update(descriptor_uniform_io_contract_identical=True,
                verified_contract_sha256=hashlib.sha256(json.dumps(variant_contract,sort_keys=True).encode("utf-8")).hexdigest())
        manifest["spirv_capabilities"] = layout["capabilities"]
        manifest["optimization"] = verify_optimized_layout(before, layout,manifest.get("std140_nested_record_hoist"))
        manifest["optimization"]["unoptimized_sha256"] = hashlib.sha256(baseline.read_bytes()).hexdigest()
        # Dead pointer records may legitimately disappear. Surviving records
        # were checked against the baseline, itself checked against the ABI.
        uniform_reflection(manifest, layout)
        manifest["descriptor_contract"] = descriptor_contract(layout,manifest.get("std140_nested_record_hoist"))
        if manifest.get("texture64_preflight"):
            token = manifest["texture64_preflight"]
            uniforms = [u for u in manifest["loose_uniforms"] if u["name"] == "g_constants"]
            native = [d for d in manifest["descriptor_contract"] if d["set"] == 2 and d["binding"] == 96]
            if token.get("host_only_storage"):
                if stage not in ("vert","frag") or len(uniforms)!=1 or uniforms[0].get("active") or uniforms[0].get("gl_location")!=0 or len(native)!=1 or native[0]["vk_type"]!=1 or native[0]["count"]!=1 or any(d["set"]==3 and d["binding"]==STAGES[stage] for d in manifest["descriptor_contract"]):
                    raise Unsupported("TEXTURE64_HOST_STORAGE_LAYOUT","constant alias requires original host storage and no fabricated native UBO")
                manifest["host_token_storage"]=[{"version":1,"gl_location":0,"array_elements":1,"array_stride":16,"bytes":16,
                                                  "scalar_kind":"float","scalar_bytes":4,"components":4,"name":"g_constants",
                                                  "stage":stage,"native_descriptor_present":False,"original_declaration_proved":True}]
                token.update(uniform_offset=0,token_bytes=8,uniform_array_stride=16,uniform_descriptor_set=4294967295,
                             uniform_descriptor_binding=4294967295,storage_kind="HOST_GL")
            elif len(uniforms) != 1 or not uniforms[0].get("active") or uniforms[0].get("gl_location") != 0 or uniforms[0].get("array_elements") != token["array_elements"] or uniforms[0].get("array_stride") != 16 or uniforms[0].get("scalar_kind") != "float" or uniforms[0].get("scalar_bytes") != 4 or uniforms[0].get("components") != 4 or len(native) != 1 or native[0]["vk_type"] != 1 or native[0]["count"] != token["descriptor_count"]:
                raise Unsupported("TEXTURE64_PREFLIGHT_LAYOUT", "compiled token uniform/consumer descriptor disagrees with the proved bounded contract")
            else:
                token.update(uniform_offset=uniforms[0]["offset"], token_bytes=8, uniform_array_stride=16,
                             uniform_descriptor_set=3,uniform_descriptor_binding=1,storage_kind="NATIVE_UBO")
            token["consumers"] = [{"array_element":element,"token_offset":token["uniform_offset"]+16*element,
                                   "token_bytes":8,"consumer_slot":element} for element in range(token["array_elements"])]
        manifest["storage_image_format_requirements"] = [dict(set=d["set"], binding=d["binding"], **d["storage_image_format"])
                                                          for d in manifest["descriptor_contract"] if d.get("storage_image_format")]
        for mapping in manifest["resource_mappings"]:
            descriptors = [d for d in manifest["descriptor_contract"] if (d["set"], d["binding"]) == (mapping["set"], mapping["binding"])]
            mapping["active"] = bool(descriptors)
            if len(descriptors) > 1:
                raise Unsupported("RESOURCE_BINDING_ALIAS", "compiled resource bindings alias unexpectedly")
            if descriptors:
                expected = {"UBO": (6,), "SSBO": (7,), "SAMPLED": (1, 4), "IMAGE": (3, 5)}[mapping["domain"]]
                if descriptors[0]["vk_type"] not in expected or (mapping["domain"] in ("SAMPLED", "IMAGE") and mapping["gl_binding"] + descriptors[0]["count"] > 48):
                    raise Unsupported("RESOURCE_BINDING_REFLECTION", "compiled resource type/array disagrees with original domain mapping")
        for rename in manifest.get("interface_member_renames",[]):
            values=[i for i in interface_contract(layout)if i["name"]==rename["instance"]+"."+rename["compiled_member"]]
            if len(values)!=1 or (values[0]["storage"],values[0]["kind"],values[0]["scalar_bytes"],values[0]["components"],values[0]["span"],values[0]["flat"],values[0]["no_perspective"])!=(3 if stage=="vert"else 1,"uint",8,1,1,True,False):
                raise Unsupported("FLAT_TOKEN_IO_REFLECTION", "renamed member must retain a full unsigned64 flat scalar interstage IO value")
            rename.update(compiled_io_verified=True,native_location=values[0]["location"],native_component_slots=2)
        manifest["interface_contract"] = interface_contract(layout,manifest.get("interface_member_renames"))
        if stage == "comp":
            sizes = [mode["values"] for mode in layout["execution_modes"] if mode["opcode"] == 16 and mode["mode"] == 17]
            if len(sizes) != 1 or len(sizes[0]) != 3 or any(value < 1 for value in sizes[0]):
                raise Unsupported("COMPUTE_LOCAL_SIZE", "literal compiled compute local size is required; specialization is unsupported")
            if layout["workgroup_variable_count"]:
                if sizes[0]!=[16,16,1]:
                    raise Unsupported("COMPUTE_WORKGROUP_MEMORY", "proved shared-memory shader requires exact 16x16x1 local size")
                declared=fixed_workgroup_memory(manifest,before)
                compiled=fixed_workgroup_memory(manifest,layout)
                if declared!=compiled:
                    raise Unsupported("COMPUTE_WORKGROUP_MEMORY", "optimized workgroup allocation differs from its proved baseline")
                manifest["compute_workgroup_memory"]=compiled
            manifest["compute_local_size"] = sizes[0]
        features = manifest["required_features"]
        for feature in capability_requirements(layout["capabilities"]):
            if feature not in features:
                features.append(feature)
        if (layout["storage_buffer_store_count"] or layout["storage_image_write_count"]) and stage in ("vert", "frag"):
            feature = "vertexPipelineStoresAndAtomics" if stage == "vert" else "fragmentStoresAndAtomics"
            if feature not in features:
                features.append(feature)
        manifest.update(compile_ok=True, spirv_path=str(spirv), spirv_sha256=hashlib.sha256(binary).hexdigest(),
                        translated_sha256=hashlib.sha256(transformed.read_bytes()).hexdigest(), reflection=layout)
        if available_features is not None:
            missing = sorted(set(features) - available_features)
            manifest["missing_features"] = missing
            if missing:
                raise Unsupported("DEVICE_FEATURES_MISSING", "actual enabled device features missing: " + ", ".join(missing))
            manifest["module_ready"] = True
    except (Unsupported, subprocess.TimeoutExpired, UnicodeError, json.JSONDecodeError) as exc:
        manifest["failure"] = {"code": getattr(exc, "code", "COMPILER_INPUT_OR_TIMEOUT"), "detail": str(exc)}
    path = output / (stem + ".json")
    path.write_text(json.dumps(manifest, indent=2) + "\n", encoding="utf-8")
    return manifest


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--input", type=Path, required=True)
    parser.add_argument("--stage", choices=STAGES, required=True)
    parser.add_argument("--output", type=Path, default=ROOT / "build/boot-vulkan-shaders")
    parser.add_argument("--metadata", type=Path)
    parser.add_argument("--glslang", type=Path, default=COMPILER)
    parser.add_argument("--features", default="", help="comma-separated actually enabled Vulkan feature names; default empty")
    parser.add_argument("--layout", type=Path, help="C-readable layout TSV; defaults next to --metadata")
    parser.add_argument("--link-producer", type=Path, help="program-owned fragment variant using actual vertex compilation metadata; never replace shared module")
    parser.add_argument("--draw-clip-depth",type=lambda value:int(value,0),help="program-owned vertex draw variant for GL negative-one-to-one clip depth0x935e")
    args = parser.parse_args()
    try:
        exact_spirv = args.output if args.output.suffix.lower() == ".spv" else None
        layout_path = args.layout or (args.metadata.with_suffix(".layout.tsv") if args.metadata else None)
        for path in (exact_spirv, args.metadata, layout_path):
            if path and not path.resolve().is_relative_to((ROOT / "build").resolve()):
                raise Unsupported("OUTPUT_PATH", "shader artifacts must stay in ignored build directory")
        if exact_spirv:
            # A failed recompilation must not leave a previous module usable.
            exact_spirv.unlink(missing_ok=True)
        features = {name.strip() for name in args.features.split(",") if name.strip()}
        if any(not re.fullmatch(r"[A-Za-z_]\w*", name) for name in features):
            raise Unsupported("DEVICE_FEATURE_NAME", "enabled feature list is malformed")
        result = compile_source(args.input, args.stage, exact_spirv.parent if exact_spirv else args.output, args.glslang, features, args.link_producer,args.draw_clip_depth)
        if exact_spirv and result["module_ready"]:
            exact_spirv.write_bytes(Path(result["spirv_path"]).read_bytes())
            result["spirv_path"] = str(exact_spirv.resolve())
        if layout_path:
            write_layout_sidecar(result, layout_path)
            result["layout_path"] = str(layout_path.resolve())
        if args.metadata:
            args.metadata.parent.mkdir(parents=True, exist_ok=True)
            args.metadata.write_text(json.dumps(result, indent=2) + "\n", encoding="utf-8")
    except (Unsupported, OSError) as exc:
        print(json.dumps({"compile_ok": False, "failure": {"code": getattr(exc, "code", "IO"), "detail": str(exc)}}))
        return 2
    print(json.dumps({k: result[k] for k in ("source_sha256", "stage", "compile_ok", "module_ready", "execution_tested", "failure", "spirv_path") if k in result}))
    return 0 if result["module_ready"] else 2


if __name__ == "__main__":
    raise SystemExit(main())
