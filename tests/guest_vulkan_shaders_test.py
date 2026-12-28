"""Owned shader fixtures; no captured guest shader text is checked into Git."""
import importlib.util
import json
import os
import re
from pathlib import Path
import subprocess
import sys
import unittest

ROOT = Path(__file__).resolve().parents[1]
NAMESPACE = os.environ.get("FGO_SHADER_TEST_NAMESPACE", "")
if NAMESPACE and not re.fullmatch(r"[A-Za-z0-9_-]{1,64}", NAMESPACE):
    raise ValueError("invalid owned fixture namespace")
FIXTURES = ROOT / "build/boot-vulkan-shaders/owned-fixtures"
if NAMESPACE:
    FIXTURES = FIXTURES / NAMESPACE
SPEC = importlib.util.spec_from_file_location("guest_vulkan_shaders", ROOT / "scripts/guest-vulkan-shaders.py")
FRONT = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(FRONT)

OWNED_POINTER = """#version 430
#extension GL_NV_gpu_shader5 : enable
struct OwnedRecord { float position[3]; uint marker; };
layout(std140, binding=2) uniform OwnedDispatch {
    OwnedRecord* source_records;
    OwnedRecord* destination_records;
    vec4 adjustment;
};
void main() {
    OwnedRecord temporary = source_records[gl_VertexID];
    temporary.position[0] += adjustment.x;
    destination_records[gl_VertexID] = temporary;
    gl_Position = vec4(temporary.position[0], temporary.position[1], temporary.position[2], 1.0);
}
"""


def outcome(text, stage):
    """'rejected:<code>', or the general contracts a successful translation used."""
    keys = ("texture64_handle_table", "texture64_preflight", "original_ubo_token", "local_pointers",
            "packed_local_pointer_contract", "std140_nested_record_hoist", "interface_member_renames")
    try:
        translated, info = FRONT.translate(text, stage)
    except FRONT.Unsupported as error:
        return "rejected:" + error.code
    return "+".join(key for key in keys if info.get(key)) or "plain"


class TranslationTests(unittest.TestCase):
    def test_flat_uint64_reserved_member_preserves_native_io_and_original_identity(self):
        directory=FIXTURES/"flat-token-member";directory.mkdir(parents=True,exist_ok=True)
        producer="#version 430\n#extension GL_NV_gpu_shader5:enable\nout VertexData{vec3 texcoord;flat uint64_t sampler;}result;void main(){result.texcoord=vec3(float(gl_VertexID),0.25,0.5);result.sampler=(uint64_t(0xfedcba98u)<<32)|uint64_t(0x76543210u);gl_Position=vec4(float(gl_VertexID),0,0,1);}\n"
        consumer="#version 430\n#extension GL_NV_gpu_shader5:enable\nin VertexData{vec3 texcoord;flat uint64_t sampler;}frg;layout(location=0)out vec4 result;void main(){result=vec4(float(uint(frg.sampler)),float(uint(frg.sampler>>32)),frg.texcoord.x,1);}\n"
        reflected=[]
        for stage,text in (("vert",producer),("frag",consumer)):
            source=directory/f"flat-token.{stage}.glsl";source.write_text(text,encoding="utf-8")
            missing=FRONT.compile_source(source,stage,directory,available_features=set())
            self.assertTrue(missing["compile_ok"],missing.get("failure"));self.assertEqual(missing["missing_features"],["shaderInt64"])
            result=FRONT.compile_source(source,stage,directory,available_features={"shaderInt64"})
            self.assertTrue(result["module_ready"],result.get("failure"));rename=result["interface_member_renames"][0]
            self.assertEqual(rename["original_interface_identity"],"VertexData.sampler");self.assertTrue(rename["compiled_io_verified"])
            self.assertFalse(rename["type_or_value_conversion"]);self.assertFalse(rename["token_interpretation_added"])
            value=next(i for i in result["interface_contract"]if i["name"].endswith(".sampler"))
            self.assertEqual((value["kind"],value["scalar_bytes"],value["components"],value["span"],value["flat"]),("uint",8,1,1,True))
            raw=next(i for i in FRONT.interface_contract(result["reflection"])if i["name"].endswith(".FgoFlatSamplerToken"))
            self.assertEqual(raw["location"],value["location"]);self.assertEqual(raw["storage"],3 if stage=="vert"else 1)
            reflected.append(value)
            if stage=="vert":self.assertIn([0x76543210,0xfedcba98],result["reflection"]["constants"].values())
            sidecar=directory/f"flat-token.{stage}.layout.tsv";FRONT.write_layout_sidecar(result,sidecar)
            self.assertIn("\tuint\t8\t1\t1\t0\t"+("result"if stage=="vert"else"frg")+".sampler",sidecar.read_text())
        for key in ("location","span","kind","scalar_bytes","components","flat","no_perspective"):
            self.assertEqual(reflected[0][key],reflected[1][key])

    def test_flat_reserved_member_rejects_unknown_shapes_aliases_and_token_redesign(self):
        owned="#version 430\n#extension GL_NV_gpu_shader5:enable\nout VertexData{vec3 texcoord;flat uint64_t sampler;}result;void main(){result.texcoord=vec3(0);result.sampler=uint64_t(1);gl_Position=vec4(0,0,0,1);}\n"
        # Any plain member list is accepted (only the reserved member word changes); the other shapes stay rejected.
        expected=['rejected:FLAT_TOKEN_MEMBER', 'rejected:FLAT_TOKEN_MEMBER', 'interface_member_renames', 'rejected:FLAT_TOKEN_MEMBER', 'rejected:FLAT_TOKEN_MEMBER', 'rejected:FLAT_TOKEN_MEMBER']
        for altered,stage in ((owned,"comp"),(owned.replace("out VertexData","in VertexData"),"vert"),
                              (owned.replace("vec3 texcoord","vec4 texcoord"),"vert"),
                              (owned.replace("}result;","}result[2];"),"vert"),
                              (owned.replace("gl_Position=","vec2 FgoFlatSamplerToken=vec2(0);gl_Position="),"vert"),
                              (owned.replace("result.sampler=","other.sampler=result.sampler;result.sampler="),"vert")):
            self.assertEqual(outcome(altered,stage),expected.pop(0))
        self.assertEqual(expected,[])
        # A varying token is never reinterpreted as one of the uniform-backed
        # fixed-slot cases: its consumer looks the complete 64-bit value up in
        # the full64 handle table. The token expression and the sampling call
        # stay as written; only the constructor becomes the checked lookup.
        consumer="#version 430\n#extension GL_NV_gpu_shader5:enable\nin VertexData{vec3 texcoord;flat uint64_t sampler;}frg;layout(location=0)out vec4 result;void main(){float opacity=texture(sampler2D(frg.sampler),frg.texcoord.xy).r;if(opacity<frg.texcoord.z){discard;}result=vec4(1.f);}\n"
        lowered,info=FRONT.translate(consumer,"frag")
        table=info["texture64_handle_table"]
        self.assertNotIn("texture64_preflight",info);self.assertNotIn("original_ubo_token",info)
        self.assertEqual((table["version"],table["descriptor_set"],table["key_binding"],table["slots"],table["null_slot"]),(1,2,103,4096,0))
        self.assertEqual(table["sampler_bindings"],{"sampler2D":98});self.assertEqual(table["token_expressions"],["frg.FgoFlatSamplerToken"])
        self.assertFalse(table["truncated_identity"]);self.assertFalse(table["native_handle_exposed"]);self.assertFalse(table["draw_ready"])
        self.assertIn("texture(FgoHandle_sampler2D[nonuniformEXT(FgoHandleSlot(frg.FgoFlatSamplerToken))],frg.texcoord.xy).r",lowered)
        self.assertIn("if(opacity<frg.texcoord.z){discard;}result=vec4(1.f);",lowered)
        # The lookup compares both 32-bit words of the token with the table key.
        self.assertIn("uvec2 words=unpackUint2x32(token);",lowered);self.assertIn("all(equal(FgoHandleKeys.key[slot],words))?slot:0u",lowered)
        self.assertNotIn("sampler2D(",lowered.split("void main")[1])

    def test_four_transform_per_draw_requires_real_fourth_w_consumer(self):
        directory=FIXTURES/"four-transform";directory.mkdir(parents=True,exist_ok=True)
        owned=self.owned_per_draw_source().replace("m_transform[3]","m_transform[4]")
        owned=owned.replace("void main(){","layout(location=0)in vec4 a_position;void main(){")
        owned=owned.replace("+vec4(float(gl_VertexID));}","+vec4(float(gl_VertexID));gl_Position.w=dot(g_draws[gl_DrawIDARB].m_transform[3],a_position);}")
        source=directory/"four-transform.vert.glsl";source.write_text(owned,encoding="utf-8")
        result=FRONT.compile_source(source,"vert",directory,available_features={"shaderInt64","shaderDrawParameters"})
        self.assertTrue(result["module_ready"],result.get("failure"));proof=result["std140_nested_record_hoist"]
        self.assertEqual(proof["field_offsets"],[0,64,96,112,120]);self.assertEqual(proof["field_bytes"],[64,32,16,8,8])
        self.assertEqual(proof["array_stride"],128);self.assertEqual(proof["block_bytes"],65536)
        self.assertTrue(proof["fourth_position_w_consumer_proved"]);self.assertTrue(proof["full_baseline_fields_verified"])
        self.assertEqual(result["descriptor_contract"][0]["minimum_bytes"],65536)
        baseline=FRONT.spirv_layout(Path(result["spirv_path"]).with_suffix(".unoptimized.spv").read_bytes())
        self.assertEqual(FRONT.verify_per_draw_record(result,baseline),proof["field_names"])
        # The record layout follows from the declaration; a stage that does not read the fourth row is the same record.
        expected=['std140_nested_record_hoist', 'std140_nested_record_hoist']
        for altered in (owned.replace("gl_Position.w=dot","gl_Position.z=dot"),owned.replace("m_transform[3],a_position","m_transform[2],a_position")):
            self.assertEqual(outcome(altered,"vert"),expected.pop(0))
        self.assertEqual(expected,[])

    @staticmethod
    def owned_wind_ubo_source():
        return """#version 430
#extension GL_NV_gpu_shader5:enable
layout(std140,binding=1)uniform PerShadow{vec4 g_projection_view[4];vec4 g_wind_perturbations[2];uint64_t g_wind_perturbation_map_handle;};
layout(location=0)in vec4 owned_position;
void main(){vec4 point=owned_position;vec2 wind=textureLod(sampler2D(g_wind_perturbation_map_handle),point.xz*g_wind_perturbations[1].x+g_wind_perturbations[0].xy,0.f).rg;
point.xz+=wind*g_wind_perturbations[1].y;gl_Position=vec4(dot(g_projection_view[0],point),dot(g_projection_view[1],point),dot(g_projection_view[2],point),dot(g_projection_view[3],point));}
"""

    def test_original_ubo_wind_token_keeps_distinct_source_and_consumer_contracts(self):
        directory=FIXTURES/"wind-ubo";directory.mkdir(parents=True,exist_ok=True)
        owned=self.owned_wind_ubo_source();source=directory/"wind-ubo.vert.glsl";source.write_text(owned,encoding="utf-8")
        result=FRONT.compile_source(source,"vert",directory,available_features={"shaderInt64"})
        self.assertTrue(result["module_ready"],result.get("failure"));self.assertEqual(source.read_text(),owned)
        token=result["original_ubo_token"];self.assertEqual(token["original_token_offset"],96);self.assertEqual(token["token_bytes"],8)
        self.assertEqual(token["original_block_span"],112);self.assertEqual(token["baseline_source_layout"]["native_source_descriptor_bytes"],112)
        self.assertEqual(token["compiled_source_layout"]["native_source_descriptor_bytes"],96)
        self.assertFalse(token["compiled_source_layout"]["token_field_retained_in_native_layout"])
        self.assertFalse(token["compiled_source_layout"]["native_token_load_generated"])
        self.assertFalse(token["execution_route_verified"]);self.assertTrue(token["immutable_original_ubo_snapshot_required"])
        self.assertNotIn("texture64_preflight",result)
        self.assertEqual({(d["set"],d["binding"],d["minimum_bytes"])for d in result["descriptor_contract"]},{(0,1,96),(2,97,0)})
        lowered=re.sub(r"\s+","",Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text())
        self.assertIn("textureLod(FgoOriginalUboWindSampler,point.xz*g_wind_perturbations[1].x+g_wind_perturbations[0].xy,0.f).rg",lowered)
        self.assertIn("point.xz+=wind*g_wind_perturbations[1].y",lowered)
        sidecar=directory/"wind-ubo.layout.tsv";FRONT.write_layout_sidecar(result,sidecar)
        self.assertIn("ORIGINAL_UBO_TOKEN\t1\t1\t96\t8\t112\t0\t1\t2\t97\t0",sidecar.read_text())
        baseline=FRONT.spirv_layout(Path(result["spirv_path"]).with_suffix(".unoptimized.spv").read_bytes())
        bad=FRONT.copy.deepcopy(baseline);block=next(r for r in bad["records"]if r["name"]=="PerShadow");block["members"][2]["offset"]=88
        with self.assertRaises(FRONT.Unsupported):FRONT.verify_original_ubo_wind_token(result,bad)

    def test_original_ubo_wind_token_rejects_other_types_bindings_aliases_and_stages(self):
        owned=self.owned_wind_ubo_source()
        # Shapes outside the fixed wind-slot contract are not rejected: their constructors use the full64 handle table.
        expected=['texture64_handle_table', 'texture64_handle_table', 'texture64_handle_table', 'texture64_handle_table', 'texture64_handle_table', 'texture64_handle_table', 'texture64_handle_table']
        for altered,stage in ((owned,"frag"),(owned.replace("binding=1","binding=2"),"vert"),
                              (owned.replace("uint64_t g_wind_perturbation_map_handle","uvec2 g_wind_perturbation_map_handle"),"vert"),
                              (owned.replace("g_projection_view[4]","g_projection_view[3]"),"vert"),
                              (owned.replace("textureLod(","texture("),"vert"),
                              (owned.replace("void main(){","void main(){uint64_t alias=g_wind_perturbation_map_handle;"),"vert"),
                              (owned.replace("point.xz+=wind", "wind+=textureLod(sampler2D(g_wind_perturbation_map_handle),point.xy,0.f).rg;point.xz+=wind"),"vert")):
            self.assertEqual(outcome(altered,stage),expected.pop(0))
        self.assertEqual(expected,[])

    @staticmethod
    def owned_per_draw_source():
        # Owned minimal algorithm exercising the recovered field ABI. It is
        # not the captured executable's shader body.
        return """#version 430
#extension GL_NV_gpu_shader5:enable
#extension GL_ARB_shader_draw_parameters:enable
layout(std140,binding=0)uniform PerDraw{
struct{vec4 m_transform[3];vec4 m_texcoord_transforms[2];vec4 m_dissolve_protect_sphere;
uint64_t m_opacity_map;vec2 m_dissolve_noise_texcoord_scale;}g_draws[512];};
void main(){gl_Position=g_draws[gl_DrawIDARB].m_transform[0]+vec4(float(gl_VertexID));}
"""

    def test_per_draw_anonymous_hoist_proves_full_std140_and_native_draw_index(self):
        directory=FIXTURES/"per-draw";directory.mkdir(parents=True,exist_ok=True)
        owned=self.owned_per_draw_source();source=directory/"per-draw.vert.glsl";source.write_text(owned,encoding="utf-8")
        result=FRONT.compile_source(source,"vert",directory,available_features={"shaderDrawParameters","shaderInt64"})
        self.assertTrue(result["module_ready"],result.get("failure"));self.assertEqual(source.read_text(),owned)
        proof=result["std140_nested_record_hoist"]
        self.assertEqual(proof["field_offsets"],[0,48,80,96,104]);self.assertEqual(proof["field_bytes"],[48,32,16,8,8])
        self.assertEqual(proof["array_stride"],112);self.assertEqual(proof["block_bytes"],57344)
        self.assertTrue(proof["full_baseline_fields_verified"]);self.assertTrue(proof["compiled_layout_verified"])
        self.assertEqual(proof["optimized_surviving_fields"],["m_transform"])
        self.assertEqual(result["descriptor_contract"][0]["minimum_bytes"],57344)
        self.assertTrue(result["draw_id_contract"]["compiled_builtin_verified"]);self.assertFalse(result["draw_id_contract"]["execution_route_verified"])
        self.assertIn(4427,result["spirv_capabilities"])
        lowered=Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text()
        self.assertIn("struct "+proof["private_record"],lowered);self.assertIn("gl_DrawIDARB",lowered)
        baseline=FRONT.spirv_layout(Path(result["spirv_path"]).with_suffix(".unoptimized.spv").read_bytes())
        self.assertEqual(FRONT.verify_per_draw_record(result,baseline),proof["field_names"])
        # Logical same-name declarations must not steal the descriptor's actual
        # Block->array->record identity during the storage ABI check.
        duplicate=FRONT.copy.deepcopy(baseline)
        original_record=next(r for r in duplicate["records"]if r["name"]==proof["private_record"])
        logical=FRONT.copy.deepcopy(original_record);logical["id"]+=5000
        for member in logical["members"]:member["offset"]=None
        duplicate["records"].insert(0,logical)
        self.assertEqual(FRONT.verify_per_draw_record(result,duplicate),proof["field_names"])
        block=next(r for r in baseline["records"]if r["name"]=="PerDraw");array_id=block["members"][0]["type_id"]
        for mode in ("offset","stride","count","missing_field"):
            bad=FRONT.copy.deepcopy(baseline)
            record=next(r for r in bad["records"]if r["id"]==original_record["id"])
            if mode=="offset":record["members"][3]["offset"]=97
            elif mode=="stride":next(a for a in bad["array_strides"]if a["type_id"]==array_id)["stride"]=96
            elif mode=="count":bad["constants"][str(bad["types"][str(array_id)]["operands"][1])]=511
            else:record["members"].pop()
            with self.assertRaises(FRONT.Unsupported):FRONT.verify_per_draw_record(result,bad)

    def test_per_draw_hoist_rejects_other_record_shapes_and_uniform_modes(self):
        owned=self.owned_per_draw_source()
        # A four-row record without the fourth-row consumer is the same declared record; other shapes stay rejected.
        expected=['std140_nested_record_hoist', 'rejected:PER_DRAW_NESTED_RECORD', 'rejected:PER_DRAW_NESTED_RECORD', 'rejected:PER_DRAW_NESTED_RECORD', 'rejected:PER_DRAW_NESTED_RECORD', 'rejected:PER_DRAW_NESTED_RECORD']
        for altered in (owned.replace("m_transform[3]","m_transform[4]"),owned.replace("g_draws[512]","g_draws[513]"),
                        owned.replace("std140","std430"),owned.replace("vec2 m_dissolve_noise_texcoord_scale","vec3 m_dissolve_noise_texcoord_scale"),
                        owned.replace("}g_draws","float another_field;}g_draws"),owned.replace("gl_DrawIDARB","0")):
            self.assertEqual(outcome(altered,"vert"),expected.pop(0))
        self.assertEqual(expected,[])

    def test_draw_id_is_native_builtin_not_constant_and_requires_execution_receipt(self):
        directory=FIXTURES/"draw-index";directory.mkdir(parents=True,exist_ok=True)
        owned="#version 430\n#extension GL_ARB_shader_draw_parameters:enable\nlayout(std140,binding=0)uniform OwnedDraws{vec4 owned_draws[4];};void main(){gl_Position=owned_draws[gl_DrawIDARB];}\n"
        source=directory/"draw-index.vert.glsl";source.write_text(owned,encoding="utf-8")
        missing=FRONT.compile_source(source,"vert",directory,available_features=set())
        self.assertTrue(missing["compile_ok"],missing.get("failure"));self.assertFalse(missing["module_ready"])
        self.assertEqual(missing["missing_features"],["shaderDrawParameters"])
        result=FRONT.compile_source(source,"vert",directory,available_features={"shaderDrawParameters"})
        self.assertTrue(result["module_ready"],result.get("failure"));self.assertIn(4427,result["spirv_capabilities"])
        self.assertEqual(result["draw_id_contract"]["spirv_builtin"],4426)
        self.assertTrue(result["draw_id_contract"]["compiled_builtin_verified"])
        self.assertFalse(result["draw_id_contract"]["draw_index_forced_zero"])
        self.assertFalse(result["draw_id_contract"]["execution_route_verified"])
        native_input=next(i for i in result["reflection"]["interfaces"]if i["builtin"]==4426)
        self.assertEqual(native_input["storage_class"],1)
        lowered=Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text()
        self.assertIn("owned_draws[gl_DrawIDARB]",lowered)
        binary=Path(result["spirv_path"]).read_bytes();words=FRONT.struct.unpack("<"+"I"*(len(binary)//4),binary)
        builtin_variable=None;loads={};indices=[];at=5
        while at<len(words):
            count=words[at]>>16;opcode=words[at]&65535;values=words[at+1:at+count]
            if opcode==71 and values[1:]==(11,4426):builtin_variable=values[0]
            if opcode==61:loads[values[1]]=values[2]
            if opcode==65:indices.extend(values[3:])
            at+=count
        self.assertIsNotNone(builtin_variable)
        self.assertTrue(any(address==builtin_variable and value in indices for value,address in loads.items()))
        sidecar=directory/"draw-index.layout.tsv";FRONT.write_layout_sidecar(result,sidecar)
        self.assertIn("DRAW_ID_ABI\t1\t4426",sidecar.read_text())

    def test_draw_id_rejects_unproved_stage_spelling_and_extension(self):
        owned="#version 430\n#extension GL_ARB_shader_draw_parameters:enable\nlayout(binding=0)uniform OwnedDraws{vec4 owned_draws[4];};void main(){gl_Position=owned_draws[gl_DrawIDARB];}\n"
        for altered,stage in ((owned,"frag"),(owned.replace("#extension GL_ARB_shader_draw_parameters:enable\n",""),"vert"),
                              (owned.replace("gl_DrawIDARB","gl_DrawID"),"vert"),
                              (owned.replace("gl_DrawIDARB","gl_BaseVertexARB"),"vert")):
            with self.assertRaises(FRONT.Unsupported):FRONT.translate(altered,stage)

    def test_vertex_draw_clip_variant_preserves_compiled_contract_and_returns(self):
        directory=FIXTURES/"draw-clip";directory.mkdir(parents=True,exist_ok=True)
        owned="#version 430\nlayout(binding=0)uniform OwnedMatrix{vec4 matrix_rows[4];};layout(location=5)uniform vec4 owned_adjust;layout(location=0)in vec3 owned_position;layout(location=1)in vec4 owned_color;layout(location=0)out vec4 owned_tint;void main(){owned_tint=owned_color;gl_Position=vec4(owned_position,1.0)+matrix_rows[0]+owned_adjust;if(owned_position.z<0.0){return;}gl_Position.z+=matrix_rows[1].z+matrix_rows[2].z+matrix_rows[3].z;}\n"
        source=directory/"clip.vert.glsl";source.write_text(owned,encoding="utf-8")
        original=FRONT.compile_source(source,"vert",directory/"original",available_features=set())
        variant=FRONT.compile_source(source,"vert",directory/"variant",available_features=set(),draw_clip_depth=0x935e)
        self.assertTrue(original["module_ready"],original.get("failure"));self.assertTrue(variant["module_ready"],variant.get("failure"))
        for key in ("descriptor_contract","interface_contract","loose_uniform_descriptor"):
            self.assertEqual(original[key],variant[key])
        self.assertEqual(FRONT.clip_layout_contract(original,original["reflection"]),FRONT.clip_layout_contract(variant,variant["reflection"]))
        proof=variant["vertex_clip_depth_variant"];self.assertTrue(proof["descriptor_uniform_io_contract_identical"]);self.assertTrue(proof["early_returns_preserved"])
        self.assertNotEqual(original["spirv_sha256"],variant["spirv_sha256"])
        transformed=Path(variant["spirv_path"]).with_suffix(".vk.glsl").read_text()
        self.assertIn("return;",transformed);self.assertIn(proof["original_main_helper"]+"();gl_Position.z=(gl_Position.z+gl_Position.w)*0.5;",transformed)
        sidecar=directory/"clip.layout.tsv";FRONT.write_layout_sidecar(variant,sidecar)
        self.assertIn("VERTEX_CLIP_DEPTH\t1\t37726\t37727",sidecar.read_text())

    def test_vertex_draw_clip_variant_rejects_unknown_entry_stage_and_coordinates(self):
        owned="#version 450\nvoid main(){gl_Position=vec4(0.0,0.0,-0.5,1.0);}\n"
        for source,stage,depth in ((owned,"frag",0x935e),(owned,"vert",0x935f),(owned,"vert",0),
                                   (owned.replace("gl_Position=","vec4 ignored="),"vert",0x935e),
                                   (owned+"void later(){}\n","vert",0x935e),
                                   (owned.replace("gl_Position=","main();gl_Position="),"vert",0x935e)):
            with self.assertRaises(FRONT.Unsupported):FRONT.vertex_clip_variant(source,stage,depth,"0123456789abcdef")

    def test_vertex_draw_clip_independent_visibility_reference(self):
        for w in (0.5,1.0,2.0,16.0):
            for ratio in (-2.0,-1.01,-1.0,-0.75,-0.5,0.0,0.5,1.0,1.01,2.0):
                z=ratio*w;converted=(z+w)*0.5
                self.assertEqual(-w<=z<=w,0.0<=converted<=w)
            self.assertLess(-0.5*w,0.0);self.assertTrue(0.0<(-0.5*w+w)*0.5<w)

    @staticmethod
    def owned_existential_source():
        # This is an owned minimal counter/consumer fixture, not the blur shader.
        return """#version 450
#extension GL_ARB_shader_group_vote:enable
#extension GL_ARB_shader_ballot:enable
#extension GL_NV_shader_thread_group:enable
layout(local_size_x=(16),local_size_y=(16))in;
layout(binding=0,r32f)uniform writeonly image2D owned_output;
shared vec2 s_values[961];shared int s_have_valid_texel;
void main(){
float min_shadow=1.f;
if(0==(gl_LocalInvocationID.x+gl_LocalInvocationID.y)){s_have_valid_texel=0;memoryBarrierShared();}barrier();
float shadow=float(gl_LocalInvocationIndex%3u)*0.5;
min_shadow=min(min_shadow,shadow);s_values[gl_LocalInvocationIndex]=vec2(shadow,2.0);
uint activeThreads=activeThreadsNV();uint firstLaneId=findLSB(activeThreads);
bool have_valid_ao=(0!=ballotThreadNV(min_shadow<1.f));
if((firstLaneId==gl_ThreadInWarpNV)&&have_valid_ao){atomicAdd(s_have_valid_texel,1);}
memoryBarrierShared();barrier();
float owned_value=s_values[gl_LocalInvocationIndex].x;
if(0<s_have_valid_texel){owned_value+=3.0;}
imageStore(owned_output,ivec2(gl_GlobalInvocationID.xy),vec4(owned_value));}
"""

    def test_workgroup_existential_compiler_and_fixed_memory(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True)
        source=directory/"workgroup-existential.comp.glsl";source.write_text(self.owned_existential_source(),encoding="utf-8")
        result=FRONT.compile_source(source,"comp",directory,available_features=set())
        self.assertTrue(result["module_ready"],result.get("failure"))
        self.assertEqual(result["compute_local_size"],[16,16,1]);self.assertEqual(result["compute_workgroup_memory"]["declared_bytes"],7692)
        proof=result["workgroup_existential_lowering"];self.assertFalse(proof["internal_numeric_count_preserved"])
        self.assertTrue(proof["boolean_observer_preserved"]);self.assertEqual(proof["maximum_count"],256)
        self.assertIsNone(proof["subgroup_size_assumed"]);self.assertFalse(proof["generic_nv_emulation"])
        self.assertEqual(result["required_features"],[])
        self.assertFalse(result["compute_workgroup_memory"]["native_limit_checked_here"])
        lowered=Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text()
        self.assertNotIn("activeThreadsNV",lowered);self.assertNotIn("ballotThreadNV",lowered)
        self.assertEqual(lowered.count("barrier();"),2)
        sidecar=directory/"workgroup-existential.layout.tsv";FRONT.write_layout_sidecar(result,sidecar)
        self.assertIn("WORKGROUP_MEMORY\t1\t7692",sidecar.read_text())

    def test_workgroup_existential_rejects_extra_observers_and_control(self):
        owned=self.owned_existential_source()
        for altered in (owned.replace("if(0<s_have_valid_texel)","if(1<s_have_valid_texel)"),
                        owned.replace("owned_value+=3.0;","owned_value+=float(s_have_valid_texel);"),
                        owned.replace("atomicAdd(s_have_valid_texel,1)","atomicAdd(s_have_valid_texel,2)"),
                        owned.replace("s_have_valid_texel=0","s_have_valid_texel=1"),
                        owned.replace("uint activeThreads=","if(shadow>0.0){uint activeThreads=").replace("memoryBarrierShared();barrier();\nfloat", "}memoryBarrierShared();barrier();\nfloat"),
                        owned.replace("float shadow=","if(gl_LocalInvocationIndex==0u)return;float shadow="),
                        owned.replace("local_size_x=(16)","local_size_x=(8)"),
                        owned.replace("float owned_value=","uint topology=gl_WarpIDNV;float owned_value="),
                        owned.replace("float owned_value=","bool additional=allInvocationsARB(true);float owned_value=")):
            with self.assertRaises(FRONT.Unsupported):FRONT.translate(altered,"comp")

    def test_workgroup_shared_memory_rejects_unproved_types_and_extent(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True);owned=self.owned_existential_source()
        for i,altered in enumerate((owned.replace("s_values[961]","s_values[900]"),owned.replace("shared vec2 s_values","shared vec3 s_values").replace("=vec2(shadow,2.0)","=vec3(shadow,2.0,4.0)"))):
            source=directory/f"workgroup-unproved-{i}.comp.glsl";source.write_text(altered,encoding="utf-8")
            result=FRONT.compile_source(source,"comp",directory,available_features=set())
            self.assertFalse(result["module_ready"]);self.assertEqual(result["failure"]["code"],"COMPUTE_WORKGROUP_MEMORY")

    def test_workgroup_existential_independent_partition_reference(self):
        # Different partitions deliberately include non-dense lane membership.
        # Count is not compared, because only positivity is the proved observer.
        families=[ [list(range(i,min(i+n,256)))for i in range(0,256,n)]for n in (1,7,31,32,64,128,256)]
        families.append([list(range(i,256,17))for i in range(17)])
        cases=[[False]*256,[True]*256,[i%7==0 for i in range(256)]]
        for lane in (0,1,31,32,63,64,127,128,255):cases.append([i==lane for i in range(256)])
        # IEEE comparison with NaN is false in both original ballot input and
        # lowered branch; it is never replaced by an ordered min reduction.
        samples=[float("nan"),float("inf"),float("-inf"),0.0,1.0,0.999]
        cases.append([samples[i%len(samples)]<1.0 for i in range(256)])
        for values in cases:
            new_count=sum(1 for value in values if value)
            self.assertLessEqual(new_count,256)
            for groups in families:
                old_count=sum(1 for group in groups if any(values[i]for i in group))
                self.assertEqual(old_count>0,new_count>0)

    def test_only_terminal_main_empty_declaration_removed(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True)
        source=directory/"main-terminal.vert.glsl"
        owned="#version 440\nstruct OwnedRecord{float value;};\nlayout(binding=0)uniform OwnedUniform{vec4 position;};\nvoid main(){if(position.x>0.0){gl_Position=position;}else{gl_Position=vec4(0.0);}};\n"
        source.write_text(owned,encoding="utf-8")
        ready=FRONT.compile_source(source,"vert",directory,available_features=set())
        self.assertTrue(ready["module_ready"],ready.get("failure"));self.assertTrue(ready["terminal_main_empty_declaration_removed"])
        normalized,removed=FRONT.normalize_terminal_main_semicolon(owned)
        self.assertTrue(removed);self.assertEqual(normalized,owned.replace("}};\n","}}\n"))
        self.assertIn("struct OwnedRecord{float value;};",normalized)
        for unchanged in (owned+";\n",owned+"void other(){}\n","void other(){};\n",owned.replace("}};\n","}}\n")):
            result,removed=FRONT.normalize_terminal_main_semicolon(unchanged)
            self.assertFalse(removed);self.assertEqual(result,unchanged)

    def test_owned_pointer_scalar_layout(self):
        translated, info = FRONT.translate(OWNED_POINTER, "vert")
        self.assertIn("GL_EXT_buffer_reference2", translated)
        self.assertIn("source_records.elements[gl_VertexIndex]", translated)
        self.assertIn("destination_records.elements[gl_VertexIndex]", translated)
        self.assertEqual(info["pointer_records"][0]["stride"], 16)
        self.assertEqual([f["offset"] for f in info["pointer_records"][0]["fields"]], [0, 12])
        self.assertIn("vertexPipelineStoresAndAtomics", info["required_features"])

    def test_multiplication_is_not_pointer_cast(self):
        text = "#version 430\nvoid main(){float x=3.0;float y=2.0;gl_Position=vec4(x*y);}\n"
        translated, info = FRONT.translate(text, "vert")
        self.assertEqual(info["pointer_records"], [])
        self.assertIn("x*y", translated)

    def test_pointer_layout_unknown_is_rejected(self):
        changed = OWNED_POINTER.replace("float position[3];", "vec3 position;")
        # Vector members follow the published vendor pointer-layout rules; the
        # derived offsets are then compared with the compiler's own.
        translated, info = FRONT.translate(changed, "vert")
        record = [r for r in info["pointer_records"] if r["type"] == "OwnedRecord"][0]
        position = [f for f in record["fields"] if f["name"] == "position"][0]
        self.assertEqual((position["kind"], position["bytes"], position["offset"] % 16), ("f32x3", 12, 0))
        nested = OWNED_POINTER.replace("float position[3];", "struct Inner{float a;}position;")
        with self.assertRaises(FRONT.Unsupported) as caught:
            FRONT.translate(nested, "vert")
        self.assertEqual(caught.exception.code, "POINTER_RECORD_LAYOUT")

    def test_parenthesized_scalar_array_literal(self):
        changed = OWNED_POINTER.replace("position[3]", "position[(( 3 ))]")
        translated, info = FRONT.translate(changed, "vert")
        self.assertIn("position[(( 3 ))]", translated)
        self.assertEqual(info["pointer_records"][0]["stride"], 16)
        self.assertEqual([f["offset"] for f in info["pointer_records"][0]["fields"]], [0, 12])
        directory = FIXTURES
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "parenthesized-array.vert.glsl"
        source.write_text(changed, encoding="utf-8")
        result = FRONT.compile_source(source, "vert", directory,
                                      available_features={"bufferDeviceAddress", "vertexPipelineStoresAndAtomics"})
        self.assertTrue(result["module_ready"], result.get("failure"))
        self.assertEqual(result["pointer_records"][0]["stride"], 16)
        self.assertIn("OwnedRecord", result["optimization"]["surviving_buffer_layouts_verified"])
        for expression in ("(3", "3)", "((3)", "(3))", "(1)+(2)", "1<<2", "TEXCOORD_COUNT", "0", "-1", "1048577", "("*17+"1"+")"*17):
            with self.assertRaises(FRONT.Unsupported) as caught:
                FRONT.scalar_array_count(expression)
            self.assertEqual(caught.exception.code, "POINTER_RECORD_ARRAY")

    def test_pointer_cast_and_texture64_fail_explicitly(self):
        # A packed-address local pointer and a sampler built from a 64-bit token
        # are lowered by the general contracts; forms outside them still fail.
        self.assertEqual(outcome("#version 430\nstruct OwnedRecord{uint x;};void main(){OwnedRecord* p=(OwnedRecord*)packPtr(uvec2(0));}", "vert"), "local_pointers")
        self.assertEqual(outcome("#version 430\nvoid main(){vec4 c=texture(sampler2D(uint64_t(1)),vec2(0));}", "vert"), "texture64_handle_table")
        for text, code in [
            ("#version 430\nstruct OwnedRecord{uint x;};struct Other{uint y;};void main(){OwnedRecord* p=(Other*)packPtr(uvec2(0));}", "LOCAL_POINTER_CAST"),
            ("#version 430\nstruct OwnedRecord{uint x;};void main(){OwnedRecord* p=(OwnedRecord*)(0);}", "LOCAL_POINTER_SOURCE"),
            ("#version 430\nstruct OwnedRecord{uint x;};void main(){OwnedRecord* p=(OwnedRecord*)packPtr(uvec2(0));OwnedRecord* q=p;}", "LOCAL_POINTER_USE"),
            ("#version 430\nvoid main(){vec4 c=texture(sampler2DRect(uint64_t(1)),vec2(0));}", "TEXTURE64_TABLE_TYPE"),
            ("#version 430\nvoid main(){vec4 c=texture(sampler2D(uint64_t(1),uint64_t(2)),vec2(0));}", "TEXTURE64_TABLE_ARGUMENT"),
        ]:
            with self.assertRaises(FRONT.Unsupported) as caught:
                FRONT.translate(text, "vert")
            self.assertEqual(caught.exception.code, code)

    def test_pointer_shadow_naked_use_and_vendor_features_rejected(self):
        for text, code in [
            (OWNED_POINTER.replace("vec4 adjustment;", "OwnedRecord* source_records; vec4 adjustment;"), "POINTER_SHADOW"),
            (OWNED_POINTER.replace("OwnedRecord temporary = source_records[gl_VertexID];", "OwnedRecord temporary = source_records[gl_VertexID]; bool same=source_records==destination_records;"), "POINTER_USE"),
            (OWNED_POINTER.replace("GL_NV_gpu_shader5", "GL_NV_shader_thread_group"), "EXTENSION"),
        ]:
            with self.assertRaises(FRONT.Unsupported) as caught:
                FRONT.translate(text, "vert")
            self.assertEqual(caught.exception.code, code)

    def test_spirv_reflection_rejects_malformed_instruction(self):
        with self.assertRaises(FRONT.Unsupported):
            FRONT.spirv_layout(bytes(20))

    def test_owned_compiler_layout_and_loose_uniform_location(self):
        directory = FIXTURES
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "owned.vert.glsl"
        source.write_text(OWNED_POINTER, encoding="utf-8")
        result = FRONT.compile_source(source, "vert", directory)
        self.assertTrue(result["compile_ok"], result.get("failure"))
        self.assertGreater(result["reflection"]["physical_storage_buffer_store_count"], 0)
        blocks = [b for b in result["reflection"]["records"] if b["name"] == "OwnedDispatch"]
        self.assertTrue(any([m["offset"] for m in b["members"]] == [0, 8, 16] for b in blocks))
        # Signed/unsigned scalar and float array packing survive compiler lowering.
        self.assertEqual(result["pointer_records"][0]["stride"], 16)
        source = directory / "owned.frag.glsl"
        source.write_text("#version 430\nlayout(location=7) uniform vec4 owned_colour;\nlayout(location=0)out vec4 result;\nvoid main(){result=owned_colour;}\n", encoding="utf-8")
        result = FRONT.compile_source(source, "frag", directory)
        self.assertTrue(result["compile_ok"], result.get("failure"))
        uniform = result["loose_uniforms"][0]
        self.assertEqual((uniform["gl_location"], uniform["offset"], uniform["active"]), (7, 0, True))
        self.assertEqual(result["loose_uniform_descriptor"], {"set": 3, "binding": 1, "block": "FgoGuestLoose", "bytes": 16})

    def test_actual_device_feature_gate_and_c_sidecar(self):
        directory = FIXTURES
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "feature-gate.vert.glsl"
        source.write_text(OWNED_POINTER, encoding="utf-8")
        missing = FRONT.compile_source(source, "vert", directory, available_features=set())
        self.assertTrue(missing["compile_ok"])
        self.assertFalse(missing["module_ready"])
        self.assertEqual(missing["failure"]["code"], "DEVICE_FEATURES_MISSING")
        accepted = FRONT.compile_source(source, "vert", directory,
                                        available_features={"bufferDeviceAddress", "vertexPipelineStoresAndAtomics"})
        self.assertTrue(accepted["module_ready"], accepted.get("failure"))
        metadata, output = directory / "features-missing.json", directory / "features-missing.spv"
        output.write_bytes(b"owned stale module sentinel")
        run = subprocess.run([sys.executable, str(ROOT / "scripts/guest-vulkan-shaders.py"), "--input", str(source),
                              "--stage", "vert", "--output", str(output), "--metadata", str(metadata)], capture_output=True)
        self.assertNotEqual(run.returncode, 0)
        rejected = json.loads(metadata.read_text())
        self.assertTrue(rejected["compile_ok"])
        self.assertFalse(rejected["module_ready"])
        self.assertFalse(output.exists())
        self.assertIn("READY\t0\t1", metadata.with_suffix(".layout.tsv").read_text())
        source = directory / "layout.frag.glsl"
        source.write_text("#version 430\nlayout(location=3)uniform vec4 owned_values[2];\nlayout(location=0)out vec4 result;\nvoid main(){result=owned_values[0]+owned_values[1];}\n", encoding="utf-8")
        result = FRONT.compile_source(source, "frag", directory, available_features=set())
        self.assertTrue(result["module_ready"], result.get("failure"))
        path = directory / "owned.layout.tsv"
        FRONT.write_layout_sidecar(result, path)
        lines = path.read_text().splitlines()
        self.assertIn("BLOCK\t3\t1\t32", lines)
        self.assertIn("LOOSE\t3\t2\t0\t32\t3\t1\tfloat\t4\t4\t1\t4\t2\t16\t0\t0\towned_values", lines)

    def test_preprocessor_active_branch_and_unknown_hardware_gate(self):
        directory = FIXTURES
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "conditional.vert.glsl"
        source.write_text("#version 430\n#define OWNED_BRANCH 1\n#if OWNED_BRANCH\nvoid main(){gl_Position=vec4(1.0);}\n#else\n#error bad branch\n#endif\n", encoding="utf-8")
        result = FRONT.compile_source(source, "vert", directory, available_features=set())
        self.assertTrue(result["module_ready"], result.get("failure"))
        source.write_text("#version 430\n#if defined(GL_UNKNOWN_DEVICE_BRANCH)\nvoid main(){}\n#else\nvoid main(){gl_Position=vec4(1.0);}\n#endif\n", encoding="utf-8")
        result = FRONT.compile_source(source, "vert", directory, available_features=set())
        self.assertFalse(result["compile_ok"])
        self.assertEqual(result["failure"]["code"], "HARDWARE_PREPROCESS_BRANCH")
        source.write_text("#version 430\n#extension GL_NV_gpu_shader5:enable\n#if defined(GL_NV_gpu_shader5)\nvoid main(){gl_Position=vec4(1.0);}\n#else\n#error inconsistent native extension\n#endif\n", encoding="utf-8")
        result = FRONT.compile_source(source, "vert", directory, available_features=set())
        self.assertTrue(result["module_ready"], result.get("failure"))
        self.assertEqual(result["preprocessing"]["hardware_macros"], {"GL_NV_gpu_shader5": True})

    def test_cli_private_output_and_failure_metadata(self):
        directory = FIXTURES
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "unknown.frag.glsl"
        source.write_text("#version 430\n#extension GL_NV_shader_thread_group:require\nvoid main(){}\n", encoding="utf-8")
        metadata, output = directory / "unknown.json", directory / "unknown.spv"
        output.write_bytes(b"owned stale module sentinel")
        run = subprocess.run([sys.executable, str(ROOT / "scripts/guest-vulkan-shaders.py"), "--input", str(source),
                              "--stage", "frag", "--output", str(output), "--metadata", str(metadata)], capture_output=True)
        self.assertNotEqual(run.returncode, 0)
        self.assertFalse(json.loads(metadata.read_text())["compile_ok"])
        self.assertFalse(output.exists())

    def test_unused_input_removed_and_uniform_offsets_preserved(self):
        directory = FIXTURES
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "unused-input.frag.glsl"
        source.write_text("#version 430\nin OwnedInputs { vec2 unused_coordinate; } owned;\n"
                          "layout(location=0)out vec4 result;\n"
                          "void main(){result=vec4(gl_FragCoord.xy,0.0,1.0);}\n", encoding="utf-8")
        result = FRONT.compile_source(source, "frag", directory, available_features=set())
        self.assertTrue(result["module_ready"], result.get("failure"))
        self.assertFalse(any(i["storage"] == 1 for i in result["interface_contract"]))
        self.assertGreater(result["optimization"]["unoptimized_interface_count"],
                           result["optimization"]["optimized_interface_count"])
        source = directory / "inactive-uniform.frag.glsl"
        source.write_text("#version 430\nlayout(location=1)uniform vec4 unused_first;\n"
                          "layout(location=2)uniform vec4 live_second;\n"
                          "layout(location=3)uniform mat4 unused_matrix;\n"
                          "layout(location=0)out vec4 result;\nvoid main(){result=live_second;}\n", encoding="utf-8")
        result = FRONT.compile_source(source, "frag", directory, available_features=set())
        self.assertTrue(result["module_ready"], result.get("failure"))
        uniforms = result["loose_uniforms"]
        self.assertEqual([u["gl_location"] for u in uniforms], [1, 2, 3])
        self.assertEqual([u["active"] for u in uniforms], [False, True, False])
        self.assertEqual((uniforms[1]["offset"], uniforms[1]["bytes"]), (16, 16))
        self.assertIn("FgoGuestLoose", result["optimization"]["surviving_buffer_layouts_verified"])
        # Layout mutation must fail instead of being accepted as optimization.
        baseline = FRONT.spirv_layout(Path(result["spirv_path"]).with_suffix(".unoptimized.spv").read_bytes())
        optimized = result["reflection"]
        block = next(r for r in optimized["records"] if r["name"] == "FgoGuestLoose")
        block["members"][0]["offset"] = 0
        with self.assertRaises(FRONT.Unsupported) as caught:
            FRONT.verify_optimized_layout(baseline, optimized)
        self.assertEqual(caught.exception.code, "OPTIMIZATION_LAYOUT_CHANGED")

    def test_compute_storage_runtime_tail_is_not_loose_uniform(self):
        directory = FIXTURES
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "storage.comp.glsl"
        source.write_text("#version 430\nlayout(local_size_x=4,local_size_y=2,local_size_z=1)in;\n"
                          "layout(std430,binding=0)buffer OwnedStorage{vec2 values[];}owned;\n"
                          "layout(location=0)uniform vec4 adjustment[2];\n"
                          "void main(){owned.values[gl_GlobalInvocationID.x]+=adjustment[0].xy+adjustment[1].xy;}\n", encoding="utf-8")
        result = FRONT.compile_source(source, "comp", directory, available_features=set())
        self.assertTrue(result["module_ready"], result.get("failure"))
        self.assertEqual(result["compute_local_size"], [4, 2, 1])
        self.assertEqual([(u["name"], u["bytes"]) for u in result["loose_uniforms"]], [("adjustment", 32)])
        storage = next(d for d in result["descriptor_contract"] if d["vk_type"] == 7)
        self.assertEqual(storage["minimum_bytes"], 0)
        self.assertEqual((storage["runtime_array"]["offset"], storage["runtime_array"]["stride"], storage["runtime_array"]["element_bytes"]), (0, 8, 8))
        path = directory / "storage.comp.layout.tsv"
        FRONT.write_layout_sidecar(result, path)
        self.assertIn("STORAGE_RUNTIME\t1\t0\t0\t8\t8\tvalues", path.read_text())
        self.assertIn("LOCAL_SIZE\t4\t2\t1", path.read_text())
        source.write_text("#version 430\nlayout(local_size_x=4)in;shared uint scratch[4];\n"
                          "layout(std430,binding=0)buffer OwnedStorage{uint result;}owned;\n"
                          "void main(){scratch[gl_LocalInvocationIndex]=gl_GlobalInvocationID.x;barrier();owned.result=scratch[3];}\n", encoding="utf-8")
        result = FRONT.compile_source(source, "comp", directory, available_features=set())
        self.assertFalse(result["module_ready"])
        self.assertEqual(result["failure"]["code"], "COMPUTE_WORKGROUP_MEMORY")

    def test_gl_resource_domains_preserve_original_bindings(self):
        directory = FIXTURES
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "resource-domains.comp.glsl"
        source.write_text("#version 430\nlayout(local_size_x=1)in;\n"
                          "layout(std140,binding=0)uniform OwnedUniform{vec4 adjustment;};\n"
                          "layout(std430,binding=0)buffer OwnedStorage{vec4 value;}owned;\n"
                          "layout(binding=0)uniform sampler2D owned_sampler;\n"
                          "layout(rgba32f,binding=0)uniform writeonly image2D owned_image;\n"
                          "void main(){vec4 v=texelFetch(owned_sampler,ivec2(0),0)+adjustment+owned.value;"
                          "owned.value=v;imageStore(owned_image,ivec2(0),v);}\n", encoding="utf-8")
        result = FRONT.compile_source(source, "comp", directory, available_features=set())
        self.assertTrue(result["module_ready"], result.get("failure"))
        self.assertEqual({(d["set"],d["binding"],d["vk_type"])for d in result["descriptor_contract"]},
                         {(0,0,6),(1,0,7),(2,0,1),(2,48,3)})
        self.assertEqual({(d["domain"],d["gl_binding"],d["set"],d["binding"],d["active"])for d in result["resource_mappings"]},
                         {("UBO",0,0,0,True),("SSBO",0,1,0,True),("SAMPLED",0,2,0,True),("IMAGE",0,2,48,True)})
        path = directory / "resource-domains.layout.tsv"
        FRONT.write_layout_sidecar(result,path)
        self.assertIn("RESOURCE_MAPPING\tIMAGE\t0\t2\t48\t1\towned_image",path.read_text())
        for text,code in [("#version 430\nuniform sampler2D owned;void main(){}", "RESOURCE_BINDING_REQUIRED"),
                          ("#version 430\nlayout(binding=48)uniform sampler2D owned;void main(){}", "RESOURCE_BINDING_RANGE"),
                          ("#version 430\nlayout(binding=1+2)uniform sampler2D owned;void main(){}", "RESOURCE_BINDING_CONSTANT")]:
            with self.assertRaises(FRONT.Unsupported)as caught:
                FRONT.translate(text,"frag")
            self.assertEqual(caught.exception.code,code)

    def test_instance_id_excludes_nonzero_first_instance(self):
        directory = FIXTURES
        directory.mkdir(parents=True, exist_ok=True)
        source = directory / "instance-id.vert.glsl"
        source.write_text("#version 430\nvoid main(){gl_Position=vec4(float(gl_InstanceID),0.0,0.0,1.0);}\n",encoding="utf-8")
        missing=FRONT.compile_source(source,"vert",directory,available_features=set())
        self.assertTrue(missing["compile_ok"],missing.get("failure"))
        self.assertFalse(missing["module_ready"])
        self.assertEqual(missing["missing_features"],["shaderDrawParameters"])
        result=FRONT.compile_source(source,"vert",directory,available_features={"shaderDrawParameters"})
        self.assertTrue(result["module_ready"],result.get("failure"))
        builtins={item["builtin"]for item in result["reflection"]["interfaces"]}
        self.assertTrue({43,4425}.issubset(builtins))
        self.assertIn(4427,result["reflection"]["capabilities"])
        words=FRONT.struct.unpack("<"+"I"*(len(Path(result["spirv_path"]).read_bytes())//4),Path(result["spirv_path"]).read_bytes())
        variables,loads,subtracts={}, {}, []
        position=5
        while position<len(words):
            count,opcode=words[position]>>16,words[position]&65535
            values=words[position+1:position+count]
            if opcode==71 and values[1]==11 and values[2]in (43,4425):variables[values[2]]=values[0]
            if opcode==61:loads[values[2]]=values[1]
            if opcode==130:subtracts.append((values[2],values[3]))
            position+=count
        self.assertIn((loads[variables[43]],loads[variables[4425]]),subtracts)
        self.assertFalse(result["draw_index_contract"]["first_instance_forced_zero"])
        self.assertEqual(result["draw_index_contract"]["translated"],"gl_InstanceIndex - gl_BaseInstanceARB")
        for name in ("gl_BaseVertex","gl_BaseVertexARB","gl_BaseInstance","gl_BaseInstanceARB","gl_DrawID","gl_DrawIDARB"):
            with self.assertRaises(FRONT.Unsupported)as caught:
                FRONT.translate("#version 430\nvoid main(){gl_Position=vec4(float("+name+"));}\n","vert")
            self.assertEqual(caught.exception.code,"DRAW_INDEX_ABI")

    def test_program_owned_fragment_xy_variant(self):
        directory=FIXTURES/"program-link"
        directory.mkdir(parents=True,exist_ok=True)
        producer=directory/"owned.vert.glsl"
        producer.write_text("#version 430\nout OwnedData{vec2 coordinate;}result;void main(){"
                            "gl_Position=vec4(1.0);result.coordinate=vec2(float(gl_VertexID));}\n",encoding="utf-8")
        vertex=FRONT.compile_source(producer,"vert",directory,available_features=set())
        self.assertTrue(vertex["module_ready"],vertex.get("failure"))
        receipt=directory/("vert_"+vertex["source_sha256"]+".json")
        consumer=directory/"owned.frag.glsl"
        fragment="#version 430\nlayout(binding=0)uniform sampler2D owned_sampler;\nin OwnedData{vec4 coordinate;}frg;\nlayout(location=0)out vec4 result;\nvoid main(){result=textureLod(owned_sampler,frg.coordinate.xy,0.f);}\n"
        consumer.write_text(fragment,encoding="utf-8")
        original=FRONT.compile_source(consumer,"frag",directory,available_features=set())
        original_binary=Path(original["spirv_path"]).read_bytes()
        variant=FRONT.compile_source(consumer,"frag",directory/"program-1",available_features=set(),link_producer=receipt)
        self.assertTrue(variant["module_ready"],variant.get("failure"))
        self.assertEqual([i["components"]for i in original["interface_contract"]if i["storage"]==1],[4])
        self.assertEqual([i["components"]for i in variant["interface_contract"]if i["storage"]==1],[2])
        self.assertEqual(Path(original["spirv_path"]).read_bytes(),original_binary)
        self.assertFalse(variant["program_link_variant"]["default_or_padding_values_introduced"])
        for expression in ("frg.coordinate", "frg.coordinate.zw", "frg.coordinate.xz"):
            consumer.write_text(fragment.replace("frg.coordinate.xy",expression),encoding="utf-8")
            rejected=FRONT.compile_source(consumer,"frag",directory/"rejected",available_features=set(),link_producer=receipt)
            self.assertFalse(rejected["module_ready"])
        consumer.write_text(fragment,encoding="utf-8")
        producer.write_text(producer.read_text().replace("vec2 coordinate","vec4 coordinate").replace("result.coordinate=vec2","result.coordinate=vec4"),encoding="utf-8")
        vertex4=FRONT.compile_source(producer,"vert",directory,available_features=set())
        receipt4=directory/("vert_"+vertex4["source_sha256"]+".json")
        rejected=FRONT.compile_source(consumer,"frag",directory/"program-2",available_features=set(),link_producer=receipt4)
        self.assertFalse(rejected["module_ready"])
        self.assertEqual(rejected["failure"]["code"],"LINK_VARIANT_INTERFACE")

    def test_proven_packed_light_pointer_full64_readonly_layout(self):
        directory=FIXTURES
        directory.mkdir(parents=True,exist_ok=True)
        source=directory/"packed-light.vert.glsl"
        owned="#version 430\n#extension GL_NV_shader_buffer_load:enable\nlayout(location=0)uniform vec4 g_constants[5];\nstruct Light{vec4 m_sphere;vec4 m_color;};\nvoid main(){const Light* ls=(const Light*)packPtr(floatBitsToUint(g_constants[3].zw));vec4 a=ls[0].m_sphere;vec4 b=ls[0].m_color;gl_Position=a+b;}\n"
        source.write_text(owned,encoding="utf-8")
        result=FRONT.compile_source(source,"vert",directory,available_features={"shaderInt64","bufferDeviceAddress"})
        self.assertTrue(result["module_ready"],result.get("failure"))
        self.assertEqual(result["pointer_records"][0]["stride"],32)
        self.assertEqual(result["pointer_records"][0]["alignment"],16)
        self.assertEqual([m["offset"]for m in result["pointer_records"][0]["fields"]],[0,16])
        self.assertEqual(result["reflection"]["physical_storage_buffer_store_count"],0)
        self.assertEqual(result["packed_local_pointer_contract"]["low32_component"],"z")
        self.assertEqual(result["packed_local_pointer_contract"]["high32_component"],"w")
        self.assertEqual(result["loose_uniforms"][0]["bytes"],80)
        binary=Path(result["spirv_path"]).read_bytes();words=FRONT.struct.unpack("<"+"I"*(len(binary)//4),binary)
        position=5;readonly=False;unsigned64=False;physical=False
        while position<len(words):
            count,opcode=words[position]>>16,words[position]&65535;values=words[position+1:position+count]
            if(opcode==71 and len(values)>1 and values[1]==24)or(opcode==72 and len(values)>2 and values[2]==24):readonly=True
            if opcode==21 and values[1:]==(64,0):unsigned64=True
            if opcode==32 and values[1]==5349:physical=True
            position+=count
        self.assertTrue(readonly and unsigned64 and physical)
        # Shapes outside the fixed packed-Light contract use the general local-pointer lowering; unproved uses stay rejected.
        expected=['local_pointers', 'local_pointers', 'local_pointers', 'rejected:PACKED_LIGHT_POINTER_USE', 'rejected:PACKED_LIGHT_POINTER_USE']
        for altered in (owned.replace(".zw",".xy"),owned.replace("const Light*","Light*"),
                        owned.replace("vec4 m_color","vec3 m_color"),owned.replace("vec4 a=ls[0].m_sphere;","ls[0].m_sphere=vec4(1.0);vec4 a=ls[0].m_sphere;"),
                        owned.replace("ls[0].m_color","ls[0]")):
            self.assertEqual(outcome(altered,"vert"),expected.pop(0))
        self.assertEqual(expected,[])

    def test_extended_storage_format_and_unknown_capability_gates(self):
        self.assertEqual(FRONT.capability_requirements([0,1,49,50,51]),[])
        self.assertEqual(FRONT.capability_requirements([1,25,49]),["shaderImageGatherExtended"])
        for unknown in (24,27,99999):
            with self.assertRaises(FRONT.Unsupported)as caught:FRONT.capability_requirements([1,unknown])
            self.assertEqual(caught.exception.code,"UNSUPPORTED_SPIRV_CAPABILITY")
        directory=FIXTURES
        directory.mkdir(parents=True,exist_ok=True);source=directory/"extended-format.vert.glsl"
        source.write_text("#version 430\nlayout(binding=0,r11f_g11f_b10f)uniform writeonly image3D owned_image;\nvoid main(){imageStore(owned_image,ivec3(0),vec4(1.0));gl_Position=vec4(0.0);}\n",encoding="utf-8")
        missing=FRONT.compile_source(source,"vert",directory,available_features=set())
        self.assertTrue(missing["compile_ok"],missing.get("failure"));self.assertFalse(missing["module_ready"])
        self.assertEqual(missing["missing_features"],["vertexPipelineStoresAndAtomics"])
        ready=FRONT.compile_source(source,"vert",directory,available_features={"vertexPipelineStoresAndAtomics"})
        self.assertTrue(ready["module_ready"],ready.get("failure"));self.assertIn(49,ready["reflection"]["capabilities"])
        requirement=ready["storage_image_format_requirements"][0]
        self.assertEqual((requirement["set"],requirement["binding"],requirement["spirv_image_format"],requirement["dimension"]),(2,48,8,2))
        self.assertTrue(requirement["actual_format_properties_required_before_binding"])
        self.assertFalse(requirement["extended_formats_boolean_permission_required"])
        self.assertNotIn("shaderStorageImageExtendedFormats",ready["required_features"])

    def test_one_texture64_full_token_preflight_contract(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True)
        source=directory/"texture-token.frag.glsl"
        owned="#version 430\n#extension GL_NV_gpu_shader5:enable\nlayout(location=(0))uniform vec4 g_constants[(1)];\nin VertexData{vec4 color;vec2 texcoords[1];}frg;\nlayout(location=0)out vec4 result;void main(){result=frg.color;for(int i=0;i<(1);++i){vec4 t=textureLod(sampler2D(packUint2x32(floatBitsToUint(g_constants[i].xy))),frg.texcoords[i],0.f);uint combiner=floatBitsToUint(g_constants[i].z);result+=t*float(combiner);}}\n"
        source.write_text(owned,encoding="utf-8");result=FRONT.compile_source(source,"frag",directory,available_features=set())
        self.assertTrue(result["module_ready"],result.get("failure"));token=result["texture64_preflight"]
        self.assertTrue(token["host_full64_preflight_required"]and token["immutable_uniform_snapshot_required"]and token["retain_until_gpu_completion_required"])
        self.assertFalse(token["draw_ready"])
        self.assertEqual((token["uniform_offset"],token["token_bytes"],token["uniform_array_stride"],token["descriptor_set"],token["descriptor_binding"],token["consumer_slot"]),(0,8,16,2,96,0))
        uniform=result["loose_uniforms"][0];self.assertEqual((uniform["gl_location"],uniform["bytes"],uniform["active"]),(0,16,True))
        self.assertEqual({(d["set"],d["binding"],d["vk_type"],d["count"])for d in result["descriptor_contract"]},{(2,96,1,1),(3,1,6,1)})
        image=next(d["sampled_image"]for d in result["descriptor_contract"]if d["set"]==2)
        self.assertEqual(image,{"dimension":1,"arrayed":0,"multisampled":0,"depth":0,"scalar_kind":"float","scalar_bytes":4})
        path=directory/"texture-token.layout.tsv";FRONT.write_layout_sidecar(result,path)
        self.assertIn("TEXTURE64_PREFLIGHT\t1\t0\t0\t0\t8\t16\t3\t1\t2\t96\t0",path.read_text())
        self.assertIn("SAMPLED_IMAGE\t2\t96\t1\t0\t0\t0\tfloat\t4",path.read_text())
        call="sampler2D(packUint2x32(floatBitsToUint(g_constants[i].xy)))"
        # A token expression outside the bounded uniform-slot contract uses the full64 handle table.
        expected=['rejected:TEXTURE64_CONSUMER_CASE', 'rejected:TEXTURE64_CONSUMER_COUNT', 'rejected:TEXTURE64_CONSUMER_ALIAS', 'rejected:TEXTURE64_CONSUMER_CASE', 'texture64_handle_table']
        for altered in (owned.replace("uniform vec4 g_constants","uniform vec3 g_constants"),owned.replace("g_constants[(1)]","g_constants[(2)]"),
                        owned.replace("result+=t", "i=0;result+=t"),owned.replace("vec4 t=", "vec4 extra=textureLod("+call+",frg.texcoords[i],0.f);vec4 t="),
                        owned.replace("g_constants[i].xy","g_constants[i].zw")):
            self.assertEqual(outcome(altered,"frag"),expected.pop(0))
        self.assertEqual(expected,[])
        two=owned.replace("g_constants[(1)]","g_constants[(2)]").replace("i<(1)","i<(2)").replace("texcoords[1]","texcoords[2]")
        source.write_text(two,encoding="utf-8");result=FRONT.compile_source(source,"frag",directory,available_features=set())
        self.assertTrue(result["module_ready"],result.get("failure"));self.assertEqual(result["required_features"],[])
        self.assertEqual(result["texture64_preflight"]["iteration_order"],[0,1])
        self.assertEqual([(r["token_offset"],r["consumer_slot"])for r in result["texture64_preflight"]["consumers"]],[(0,0),(16,1)])
        self.assertEqual(result["loose_uniforms"][0]["bytes"],32)
        FRONT.write_layout_sidecar(result,path);self.assertIn("TEXTURE64_PREFLIGHT\t1\t0\t1\t16\t8\t16\t3\t1\t2\t96\t1",path.read_text())
        lowered=Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text()
        self.assertLess(lowered.index("FgoTexture64Samplers[0]"),lowered.index("FgoTexture64Samplers[1]"));self.assertNotIn("for(",lowered.replace(" ",""))
        for altered in (two.replace("[(2)]","[(3)]").replace("i<(2)","i<(3)"),two.replace("result+=t","continue;result+=t")):
            with self.assertRaises(FRONT.Unsupported):FRONT.translate(altered,"frag")
        for count in (3,8):
            family=owned.replace("g_constants[(1)]","g_constants[("+str(count)+")]").replace("i<(1)","i<("+str(count)+")").replace("texcoords[1]","texcoords["+str(count)+"]")
            source.write_text(family,encoding="utf-8");ready=FRONT.compile_source(source,"frag",directory,available_features=set())
            self.assertTrue(ready["module_ready"],ready.get("failure"));self.assertEqual(ready["required_features"],[])
            self.assertEqual(ready["texture64_preflight"]["iteration_order"],list(range(count)))
            self.assertEqual([row["token_offset"]for row in ready["texture64_preflight"]["consumers"]],[16*i for i in range(count)])
            self.assertEqual(ready["loose_uniforms"][0]["bytes"],16*count)
        beyond=owned.replace("g_constants[(1)]","g_constants[(9)]").replace("i<(1)","i<(9)").replace("texcoords[1]","texcoords[9]")
        with self.assertRaises(FRONT.Unsupported):FRONT.translate(beyond,"frag")
        with self.assertRaises(FRONT.Unsupported):FRONT.translate(owned.replace("}frg;","vec2 mask_coordinate;}frg;"),"frag")

    def test_sampled_image_traits_are_compiler_reflected(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True)
        cases=[("sampler2DShadow","vec4(texture(owned_sampler,vec3(0.0)))",{"depth":1,"arrayed":0,"scalar_kind":"float"}),
               ("sampler2DArray","textureLod(owned_sampler,vec3(0.0),0.0)",{"depth":0,"arrayed":1,"scalar_kind":"float"}),
               ("isampler2D","vec4(texelFetch(owned_sampler,ivec2(0),0))",{"depth":0,"arrayed":0,"scalar_kind":"int"})]
        for typ,expression,expected in cases:
            source=directory/(typ+".frag.glsl")
            source.write_text("#version 430\nlayout(binding=0)uniform "+typ+" owned_sampler;layout(location=0)out vec4 result;void main(){result="+expression+";}\n",encoding="utf-8")
            result=FRONT.compile_source(source,"frag",directory,available_features=set())
            self.assertTrue(result["module_ready"],result.get("failure"))
            image=result["descriptor_contract"][0]["sampled_image"]
            self.assertEqual(image["dimension"],1);self.assertEqual(image["scalar_bytes"],4)
            for key,value in expected.items():self.assertEqual(image[key],value)

    def test_exact_projected_mask_source_is_preserved(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True)
        owned="#version 430\n#extension GL_NV_gpu_shader5:enable\nlayout(location=0)uniform vec4 g_constants[1];layout(binding=0)uniform sampler2D g_mask_sampler;\nin VertexData{vec4 color;vec2 texcoords[1];vec3 mask_texcoord;}frg;layout(location=0)out vec4 result;\nvoid main(){result=frg.color;for(int i=0;i<1;++i){vec4 t=textureLod(sampler2D(packUint2x32(floatBitsToUint(g_constants[i].xy))),frg.texcoords[i],0.f);uint combiner=floatBitsToUint(g_constants[i].z);result+=t*float(combiner);}result.a*=textureLod(g_mask_sampler,frg.mask_texcoord.xy/frg.mask_texcoord.z,0.f).a;}\n"
        source=directory/"projected-mask.frag.glsl";source.write_text(owned,encoding="utf-8")
        result=FRONT.compile_source(source,"frag",directory,available_features=set())
        self.assertTrue(result["module_ready"],result.get("failure"));self.assertTrue(result["texture64_preflight"]["mask_contract"]["mask_source_unchanged"])
        mask=next(i for i in result["interface_contract"]if i["name"]=="frg.mask_texcoord")
        self.assertEqual((mask["location"],mask["components"]),(2,3))
        self.assertEqual({(d["set"],d["binding"])for d in result["descriptor_contract"]},{(2,0),(2,96),(3,1)})
        lowered=Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text().replace(" ","").replace("\n","")
        self.assertIn("result.a*=textureLod(g_mask_sampler,frg.mask_texcoord.xy/frg.mask_texcoord.z,0.f).a;",lowered)
        for altered in (owned.replace("vec3 mask_texcoord","vec4 mask_texcoord"),owned.replace("uniform sampler2D g_mask_sampler","uniform sampler2DShadow g_mask_sampler"),
                        owned.replace("mask_texcoord.z","mask_texcoord.w"),owned.replace("result.a*=textureLod(g_mask","result.r*=textureLod(g_mask"),
                        owned.replace("layout(binding=0)uniform sampler2D g_mask","layout(binding=1)uniform sampler2D g_mask")):
            with self.assertRaises(FRONT.Unsupported):FRONT.translate(altered,"frag")

    def test_constant_font_alias_uses_host_storage_without_fake_gpu_load(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True)
        header="#version 440\n#extension GL_NV_gpu_shader5:enable\nlayout(location=0)uniform vec4 g_constants[1];in VertexData{vec4 font_color;vec4 edge_color;vec2 texcoord;}frg;layout(location=0)out vec4 result;\nvoid main(){uint64_t texture_handle=packUint2x32(floatBitsToUint(g_constants[0].xy));result=vec4(texture(sampler2D(texture_handle),frg.texcoord).a);\n"
        offsets=[(-1,0),(1,0),(0,-1),(0,1),(-2,0),(2,0),(0,-2),(0,2),(-1,-1),(1,-1),(-1,1),(1,1)]
        samples=["result+=vec4(textureOffset(sampler2D(texture_handle),frg.texcoord,ivec2("+str(x)+","+str(y)+")).a);"for x,y in offsets]
        owned=header+"\n".join(samples)+"}\n";source=directory/"font-alias.frag.glsl";source.write_text(owned,encoding="utf-8")
        result=FRONT.compile_source(source,"frag",directory,available_features=set())
        self.assertTrue(result["module_ready"],result.get("failure"));self.assertEqual(result["loose_uniform_descriptor"]["bytes"],0)
        self.assertFalse(result["loose_uniforms"][0]["active"])
        self.assertEqual([(d["set"],d["binding"])for d in result["descriptor_contract"]],[(2,96)])
        self.assertEqual(result["host_token_storage"][0]["bytes"],16);self.assertFalse(result["host_token_storage"][0]["native_descriptor_present"])
        token=result["texture64_preflight"];self.assertEqual(token["storage_kind"],"HOST_GL");self.assertEqual(token["center_samples"],1)
        self.assertEqual(token["constant_offsets"],[list(pair)for pair in offsets]);self.assertFalse(token["draw_ready"])
        path=directory/"font-alias.layout.tsv";FRONT.write_layout_sidecar(result,path)
        self.assertIn("HOST_TOKEN_STORAGE\t1\t0\t1\t16\t16\tfloat\t4\t4\tg_constants",path.read_text())
        self.assertIn("TEXTURE64_PREFLIGHT\t2\t0\t0\t0\t8\t16\t4294967295\t4294967295\t2\t96\t0",path.read_text())
        lowered=Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text().replace(" ","")
        self.assertEqual(lowered.count("textureOffset("),12);self.assertEqual(lowered.count("texture("),1)
        self.assertNotIn("texture_handle",lowered)
        for x,y in offsets:self.assertIn("ivec2("+str(x)+","+str(y)+")",lowered)
        # A token expression outside the constant-alias contract uses the full64 handle table.
        expected=['texture64_handle_table', 'rejected:TEXTURE64_ALIAS_READS', 'rejected:TEXTURE64_ALIAS_MUTATION', 'rejected:TEXTURE64_ALIAS_OFFSET', 'rejected:TEXTURE64_ALIAS_READS']
        for altered in (owned.replace("g_constants[0].xy","g_constants[1].xy"),owned.replace("uint64_t texture_handle=","uint64_t texture_handle2="),
                        owned.replace("result=vec4(texture(","texture_handle=uint64_t(1);result=vec4(texture("),owned.replace("ivec2(-2,0)","ivec2(-3,0)"),
                        owned.replace("sampler2D(texture_handle)","sampler2DShadow(texture_handle)")):
            self.assertEqual(outcome(altered,"frag"),expected.pop(0))
        self.assertEqual(expected,[])

    def test_masked_font_alias_keeps_host_storage_and_mask_math(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True)
        owned="#version 440\n#extension GL_NV_gpu_shader5:enable\nlayout(location=0)uniform vec4 g_constants[1];layout(binding=0)uniform sampler2D g_mask_sampler;in VertexData{vec4 font_color;vec4 edge_color;vec2 texcoord;vec3 mask_texcoord;}frg;layout(location=0)out vec4 result;\nvoid main(){uint64_t texture_handle=packUint2x32(floatBitsToUint(g_constants[0].xy));result=vec4(texture(sampler2D(texture_handle),frg.texcoord).a);result+=vec4(textureOffset(sampler2D(texture_handle),frg.texcoord,ivec2(-1,0)).a);result*=frg.font_color+frg.edge_color;result.a*=textureLod(g_mask_sampler,frg.mask_texcoord.xy/frg.mask_texcoord.z,0.f).a;}\n"
        source=directory/"masked-font-alias.frag.glsl";source.write_text(owned,encoding="utf-8")
        result=FRONT.compile_source(source,"frag",directory,available_features=set())
        self.assertTrue(result["module_ready"],result.get("failure"));self.assertEqual(result["host_token_storage"][0]["bytes"],16)
        self.assertEqual(result["loose_uniform_descriptor"]["bytes"],0)
        self.assertEqual({(d["set"],d["binding"])for d in result["descriptor_contract"]},{(2,0),(2,96)})
        self.assertTrue(result["texture64_preflight"]["mask_contract"]["mask_source_unchanged"])
        lowered=Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text().replace(" ","").replace("\n","")
        self.assertIn("result.a*=textureLod(g_mask_sampler,frg.mask_texcoord.xy/frg.mask_texcoord.z,0.f).a;",lowered)
        self.assertEqual(lowered.count("textureOffset("),1)
        for altered in (owned.replace("vec3 mask_texcoord","vec4 mask_texcoord"),owned.replace("sampler2D g_mask_sampler","sampler2DShadow g_mask_sampler"),
                        owned.replace("mask_texcoord.z","mask_texcoord.w"),owned.replace("result.a*=textureLod(g_mask","result.r*=textureLod(g_mask")):
            with self.assertRaises(FRONT.Unsupported):FRONT.translate(altered,"frag")

    def test_vertex_texture_size_and_actual_base_instance_contract(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True)
        owned="#version 430\n#extension GL_NV_gpu_shader5:enable\n#extension GL_ARB_shader_draw_parameters:enable\nlayout(location=0)uniform vec4 g_constants[1];void main(){vec2 size=vec2(textureSize(sampler2D(packUint2x32(floatBitsToUint(g_constants[0].xy))),0));gl_Position=vec4(size,float(gl_BaseInstanceARB),1.0);}\n"
        source=directory/"vertex-token-size.vert.glsl";source.write_text(owned,encoding="utf-8")
        missing=FRONT.compile_source(source,"vert",directory,available_features=set())
        self.assertTrue(missing["compile_ok"],missing.get("failure"));self.assertEqual(missing["missing_features"],["shaderDrawParameters"])
        result=FRONT.compile_source(source,"vert",directory,available_features={"shaderDrawParameters"})
        self.assertTrue(result["module_ready"],result.get("failure"));self.assertEqual(result["loose_uniform_descriptor"]["binding"],0);self.assertEqual(result["loose_uniform_descriptor"]["bytes"],0)
        self.assertEqual(result["host_token_storage"][0]["stage"],"vert");self.assertEqual(result["host_token_storage"][0]["bytes"],16)
        self.assertIn(50,result["reflection"]["capabilities"]);self.assertIn(4427,result["reflection"]["capabilities"])
        self.assertIn(4425,{i["builtin"]for i in result["reflection"]["interfaces"]})
        self.assertFalse(result["draw_index_contract"]["first_instance_forced_zero"])
        lowered=Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text().replace(" ","")
        self.assertIn("textureSize(FgoTexture64Samplers[0],0)",lowered);self.assertIn("float(gl_BaseInstanceARB)",lowered)
        for altered in (owned.replace("g_constants[0].xy","g_constants[1].xy"),owned.replace("))),0)","))),1)"),
                        owned.replace("gl_BaseInstanceARB","gl_BaseVertexARB"),owned.replace("sampler2D(pack","sampler2DShadow(pack")):
            with self.assertRaises(FRONT.Unsupported):FRONT.translate(altered,"vert")

    def test_conditional_material_alias_preserves_both_coordinates(self):
        directory=FIXTURES;directory.mkdir(parents=True,exist_ok=True)
        owned="#version 430\n#extension GL_NV_gpu_shader5:enable\nlayout(location=0)uniform vec4 g_constants[1];in VertexData{vec4 color;vec4 texcoord;flat ivec2 material_params;}frg;layout(location=0)out vec4 result;void main(){result=frg.color;const int texture_count=frg.material_params.x;if(1==texture_count){uint64_t map_sampler=packUint2x32(floatBitsToUint(g_constants[0].xy));vec4 t=textureLod(sampler2D(map_sampler),frg.texcoord.xy,0.f);const float sa=textureLod(sampler2D(map_sampler),frg.texcoord.zw,0.f).a;if(t.a<sa){t.rgb=vec3(0.f);t.a=sa;}result+=t;}}\n"
        source=directory/"material-token.frag.glsl";source.write_text(owned,encoding="utf-8")
        result=FRONT.compile_source(source,"frag",directory,available_features=set())
        self.assertTrue(result["module_ready"],result.get("failure"));self.assertEqual(result["host_token_storage"][0]["bytes"],16)
        self.assertEqual(result["texture64_preflight"]["material_coordinates"],["xy","zw"])
        lowered=Path(result["spirv_path"]).with_suffix(".vk.glsl").read_text().replace(" ","")
        self.assertIn("if(1==texture_count)",lowered);self.assertIn("if(t.a<sa)",lowered)
        self.assertIn("textureLod(FgoTexture64Samplers[0],frg.texcoord.xy,0.f)",lowered)
        self.assertIn("textureLod(FgoTexture64Samplers[0],frg.texcoord.zw,0.f).a",lowered)
        material=next(i for i in result["interface_contract"]if i["name"]=="frg.material_params")
        self.assertTrue(material["flat"]);self.assertEqual((material["kind"],material["components"]),("int",2))
        for altered in (owned.replace("if(1==texture_count)","if(2==texture_count)"),owned.replace("frg.texcoord.zw","frg.texcoord.xz"),
                        owned.replace("flat ivec2","flat ivec3"),owned.replace(",0.f);const float",",1.f);const float"),
                        owned.replace("vec4 t=","map_sampler=uint64_t(1);vec4 t=")):
            with self.assertRaises(FRONT.Unsupported):FRONT.translate(altered,"frag")


if __name__ == "__main__":
    unittest.main()
