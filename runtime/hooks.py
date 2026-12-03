# SPDX-License-Identifier: MIT
"""Echoes-specific generated hook bodies and original revision bindings."""
import json,re,struct
from pathlib import Path
ROOT=Path(__file__).resolve().parents[1]
PROFILE=json.loads((ROOT/'title.json').read_text())
def enable_default_multiplayer_arenas(rel: Path, output: Path, binding: dict) -> None:
    from rel_format import executable_sections

    original = rel.read_bytes()
    module, sections = executable_sections(original)
    test = int(binding["map_lock_test"], 0)
    if (module != binding["module_id"] or len(sections) != 1 or sections[0].index != 1 or
            b"UnlockMap%d\0" not in original or b"UnlockMusic%d\0" not in original):
        raise ValueError("The arena mod requires the verified retail front-end module")
    catalog = (output / "native_rel_catalog.c").read_text(encoding="utf-8")
    base = re.search(r"\.module_id=60u,\.section=1u,\.canonical=0x([0-9A-F]+)u", catalog)
    if not base or not 0 < test < len(sections[0].code):
        raise ValueError("The retail front-end map predicate is missing")
    marker = f"loc_{int(base[1], 16) + test:08X}: ;\n    work += 5u;\n"
    targets = []
    for shard in output.glob("native_rel_[0-9]*.c"):
        source = shard.read_text(encoding="utf-8")
        if marker in source:
            targets.append((shard, source))
    if len(targets) != 1:
        raise ValueError("The retail front-end map predicate changed during code generation")
    shard, source = targets[0]
    if source.count(marker) != 1:
        raise ValueError("The retail front-end map predicate is ambiguous")
    # This predicate sends OPEN/CLOS to the UnlockMap%d switches. Keep the
    # original music, completion and save variables and their callers intact.
    mod = ('    { const char* setting=getenv("ECHOES_UNLOCK_MULTIPLAYER_ARENAS");\n'
           '      if (!setting || strcmp(setting,"0")!=0) r[0]=1u; }\n')
    shard.write_text(source.replace(marker, marker + mod), encoding="utf-8")


def hide_single_player_node(output: Path, binding: dict) -> None:
    catalog = (output / "native_rel_catalog.c").read_text(encoding="utf-8")
    base = re.search(rf'\.module_id={binding["module_id"]}u,\.section=1u,\.canonical=0x([0-9A-F]+)u', catalog)
    if not base:
        raise ValueError("The Echoes front-end data network is missing")
    def pc(key):
        return f"{int(base[1], 16) + int(binding[key], 0):08X}"

    entry = f"static void dr_native_body_{pc('build_network')}(DrNativeCpu* cpu, u8* mem) {{\n"
    branch = (
        "    if (dr_native_cond(cr, &ctr, 12, 2)) {\n"
        f"    goto loc_{pc('child_next')};\n"
        "    }\n"
    )
    for shard in output.glob("native_rel_[0-9]*.c"):
        source = shard.read_text(encoding="utf-8")
        head, found, rest = source.partition(entry)
        if not found:
            continue
        body, end, tail = rest.partition("\n}\n")
        if not end or body.count(branch) != 1 or f"loc_{pc('child_loop')}: ;" not in body:
            raise ValueError("The Echoes front-end child loop changed during generation")
        # Skip the authored Single Player child while constructing the root.
        # The original menu owns selection, layout, and all remaining nodes.
        body = body.replace(branch, branch +
            "    if (dr_native_echoes_hide_single_player() &&\n"
            f"        dr_native_memory_read(cpu,mem,r[26]+12u,4,true,work) == {binding['root_editor_id']}u &&\n"
            f"        dr_native_memory_read(cpu,mem,r[3]+12u,4,true,work) == {binding['single_player_editor_id']}u)\n"
            f"        goto loc_{pc('child_next')};\n")
        shard.write_text(head + entry + "    extern bool dr_native_echoes_hide_single_player(void);\n" +
                         body + end + tail, encoding="utf-8")
        return
    raise ValueError("The generated Echoes front-end root builder is missing")


def hide_single_player_label(output: Path, binding: dict, active: str) -> None:
    entry = f"static void dr_native_body_{binding['text_renderer']}(DrNativeCpu* cpu, u8* mem) {{\n"
    for shard in output.glob("native_[0-9]*.c"):
        source = shard.read_text(encoding="utf-8")
        if entry not in source:
            continue
        body = (
            "    extern bool dr_native_echoes_hide_single_player(void);\n"
            f"    if (dr_native_memory_read(cpu,mem,{active}u,1,true,cpu->work) &&\n"
            f"        dr_native_memory_read(cpu,mem,cpu->gpr[3]+12u,4,true,cpu->work) == {binding['label_editor_id']}u &&\n"
            "        dr_native_memory_read(cpu,mem,cpu->gpr[3]+4u,4,true,cpu->work) == 0 &&\n"
            "        dr_native_echoes_hide_single_player()) return;\n"
        )
        shard.write_text(source.replace(entry, entry + body), encoding="utf-8")
        return
    raise ValueError("The generated Echoes label renderer is missing")


def match_adaptive_camera_frustum(output: Path, binding: dict, pixel_aspect: str) -> Path:
    constructor = f'{int(binding["constructor"], 0):08X}'
    entry = f"static void dr_native_body_{constructor}(DrNativeCpu* cpu, u8* mem) {{\n"
    angle = "    f[25].lane[1] = f[25].lane[0] = (f32)(f[25].lane[0] * f[26].lane[0]);\n"
    callers = " ||\n        ".join(
        f"visibility_caller == {address}u" for address in binding["render_returns"])
    world_projection_return = binding["world_projection_return"]
    # The retail constructor multiplies the half-angle by the aspect before
    # taking its tangent. At wide split-screen aspects that can cross pi/2
    # and invert the sides. Use the same near-plane width as the projection.
    correction = (
        f"    const bool render_frustum = {callers};\n"
        "    const float peer_aspect = render_frustum ? dr_native_echoes_netplay_aspect(cpu,mem,work) : 0.f;\n"
        "    if (peer_aspect > 0.f || (render_frustum &&\n"
        f"        dr_native_memory_read(cpu,mem,{pixel_aspect}u,4,true,work) != 0x3F800000u)) {{\n"
        "        const float frustum_aspect = peer_aspect > 0.f ? peer_aspect : (float)f[26].lane[0];\n"
        "        float half_angle = atan2f((f32)(f[1].lane[0] * frustum_aspect), (f32)f[27].lane[0]);\n"
        f"        if (peer_aspect > 0.f && visibility_caller == {world_projection_return}u)\n"
        "            half_angle = fmaxf(half_angle, dr_native_echoes_world_projection_half_angle(cpu,mem,work));\n"
        "        f[25].lane[1] = f[25].lane[0] = half_angle;\n"
        "    } else {\n"
        f"{angle}"
        "    }\n"
    )
    matches = []
    for shard in output.glob("native_[0-9]*.c"):
        text = shard.read_text(encoding="utf-8")
        if entry in text:
            matches.append((shard, text))
    if len(matches) != 1 or matches[0][1].count(entry) != 1:
        raise ValueError("Expected one verified Echoes frustum constructor")
    shard, text = matches[0]
    head, rest = text.split(entry, 1)
    body, end, tail = rest.partition("\n}\n")
    if not end or body.count(angle) != 1:
        raise ValueError("The Echoes frustum constructor changed during code generation")
    body = ("    const u32 visibility_caller = cpu->lr;\n"
            "    extern float dr_native_echoes_netplay_aspect(DrNativeCpu*,u8*,u64);\n"
            "    extern float dr_native_echoes_world_projection_half_angle(DrNativeCpu*,u8*,u64);\n"
            + body.replace(angle, correction))
    shard.write_text("#include <math.h>\n" + head + entry + body + end + tail, encoding="utf-8")
    return shard


def fit_netplay_world(output: Path) -> None:
    # Keep the original player's camera and authored vertical FOV. Convert
    # the projection to the physical aspect of the peer's presented viewport,
    # retaining the original viewport and scissor for EFB effects.
    sites = {
        "8003AEC0": "8003B15C",  # CStateManager::SetupViewForDraw
        "80039074": "80039188",  # CStateManager::ResetViewAfterDraw
        "800ABE24": "800ABF8C",  # COrbitPointMarker::Draw
        "800AC744": "800AC854",  # CTargetingManager::Draw
    }
    for shard in output.glob("native_[0-9]*.c"):
        source = shard.read_text(encoding="utf-8")
        modified = False
        for address, call in tuple(sites.items()):
            entry = f"static void dr_native_body_{address}(DrNativeCpu* cpu, u8* mem) {{\n"
            head, found, rest = source.partition(entry)
            if not found:
                continue
            body, end, tail = rest.partition("\n}\n")
            boundary = f"    lr = DR_NATIVE_GUEST_PC(0x{call}u);\n"
            if not end or body.count(boundary) != 1:
                raise ValueError("The Echoes world projection changed during code generation")
            body = body.replace(boundary,
                "    f[2].lane[0] *= dr_native_echoes_netplay_projection_scale(cpu,mem,work);\n" + boundary)
            source = head + entry + (
                "    extern float dr_native_echoes_netplay_projection_scale(DrNativeCpu*,u8*,u64);\n"
            ) + body + end + tail
            del sites[address]
            modified = True
        if modified:
            shard.write_text(source, encoding="utf-8")
        if not sites:
            return
    raise ValueError("The generated Echoes world projection sites are missing")


def match_adaptive_split_gui(output: Path, binding: dict, pixel_aspect: str) -> None:
    address = int(binding["camera_draw"], 0)
    entry = f"static void dr_native_body_{address:08X}(DrNativeCpu* cpu, u8* mem) {{\n"
    viewport = int(binding["viewport"], 0)
    scoreboard_scope = (
        "    extern bool dr_native_scoreboard_draw(const DrNativeCpu*);\n"
        "    extern float dr_native_netplay_intro_aspect(const DrNativeCpu*);\n"
    ) if binding["scoreboard_projection"] else ""
    scoreboard = " || (gui_width == 640u && gui_height == 448u && dr_native_scoreboard_draw(cpu))" if scoreboard_scope else ""
    intro_aspect = (
        "        const f32 intro_aspect = gui_height == 448u\n"
        "            ? dr_native_netplay_intro_aspect(cpu) * (9.f / 16.f) : 0.f;\n"
    ) if scoreboard_scope else ""
    aspect_choice = "intro_aspect > 0.f ? intro_aspect : " if scoreboard_scope else ""
    split_camera = (
        scoreboard_scope +
        f"    const u32 gui_width = dr_native_memory_read(cpu,mem,0x{viewport + 8:08X}u,4,true,work);\n"
        f"    const u32 gui_height = dr_native_memory_read(cpu,mem,0x{viewport + 12:08X}u,4,true,work);\n"
        f"    if (((gui_width == 320u || gui_width == 640u) && gui_height == 224u){scoreboard}) {{\n"
        + intro_aspect +
        f"        const f32 gui_aspect = {aspect_choice}dr_native_float32(\n"
        f"            dr_native_memory_read(cpu,mem,{pixel_aspect}u,4,true,work));\n"
        "        if (isfinite(gui_aspect) && gui_aspect > 0.f && gui_aspect != 1.f) {\n"
    )
    # Expand the GUI projection around the active player's viewport center.
    # The ordinary window-sized GUI and fullscreen filters use other paths.
    projections = {
        "perspective": "            f[2].lane[1] = f[2].lane[0] = (f32)(f[2].lane[0] * gui_aspect);\n",
        "orthographic": (
            "            const f32 margin = (f32)((f[2].lane[0] - f[1].lane[0]) * (gui_aspect - 1.f) * .5f);\n"
            "            f[1].lane[1] = f[1].lane[0] = (f32)(f[1].lane[0] - margin);\n"
            "            f[2].lane[1] = f[2].lane[0] = (f32)(f[2].lane[0] + margin);\n"
        ),
    }
    for shard in output.glob("native_[0-9]*.c"):
        source = shard.read_text(encoding="utf-8")
        head, matched, rest = source.partition(entry)
        if not matched:
            continue
        body, end, tail = rest.partition("\n}\n")
        if not end or entry in rest:
            raise ValueError("Expected one verified Echoes GUI camera")
        for projection, adjustment in projections.items():
            target = int(binding[projection], 0)
            call = f"    {{ extern void dr_native_{target:08X}(DrNativeCpu*, u8*);\n"
            if body.count(call) != 1:
                raise ValueError(f"The Echoes GUI {projection} camera changed during code generation")
            body = body.replace(call, "    {\n" + split_camera + adjustment + "        }\n    }\n    }\n" + call)
        shard.write_text("#include <math.h>\n" + head + entry + body + end + tail, encoding="utf-8")
        return
    raise ValueError("The generated Echoes GUI camera is missing")


def fit_front_end_camera(output: Path, binding: dict, pixel_aspect: str) -> None:
    address = int(binding["perspective"], 0)
    entry = f"static void dr_native_body_{address:08X}(DrNativeCpu* cpu, u8* mem) {{\n"
    tangent = "    f[4].lane[1] = f[4].lane[0] = (f32)(f[1].lane[0]);\n"
    for shard in output.glob("native_[0-9]*.c"):
        source = shard.read_text(encoding="utf-8")
        head, found, rest = source.partition(entry)
        if not found:
            continue
        body, end, tail = rest.partition("\n}\n")
        if not end or body.count(tangent) != 1:
            raise ValueError("The Echoes front-end perspective changed during code generation")
        # Scripted menu widgets use the scene camera. Its horizontal FOV
        # stays fixed as the display widens, which crops the top and bottom.
        # Expand the perspective safe area relative to the authored 4:3 view
        # while leaving the separately drawn background layers alone.
        body = (
            f"    const bool front_end_camera = cpu->lr == {binding['scene_camera_return']}u;\n"
            + body.replace(tangent, tangent +
                f"    if (front_end_camera && dr_native_memory_read(cpu,mem,{binding['front_end_active']}u,1,true,work)) {{\n"
                f"        const f32 aspect = dr_native_float32(dr_native_memory_read(cpu,mem,{pixel_aspect}u,4,true,work));\n"
                "        if (aspect > 1.f && isfinite(aspect)) {\n"
                "            const f32 width_ratio = aspect * (15.f / 14.f);\n"
                "            f[4].lane[1] = f[4].lane[0] = (f32)(f[4].lane[0] * width_ratio);\n"
                "        }\n"
                "    }\n")
        )
        shard.write_text("#include <math.h>\n" + head + entry + body + end + tail, encoding="utf-8")
        return
    raise ValueError("The generated Echoes front-end perspective is missing")


def bind_keyboard_mouse(output: Path, binding: dict) -> None:
    def replace_once(text: str, before: str, after: str) -> str:
        if text.count(before) != 1:
            raise ValueError(f"The Echoes keyboard/mouse binding changed at {before!r}")
        return text.replace(before, after, 1)

    branches = {binding["turn"]: "turn", binding["strafe"]: "strafe",
                binding["free_look"]: "aim", binding["first_person_camera"]: "camera",
                binding["visor_update"]: "visor"}
    for shard in output.glob("native_[0-9]*.c"):
        source = shard.read_text(encoding="utf-8")
        modified = False
        for address, action in list(branches.items()):
            entry = f"static void dr_native_body_{address}(DrNativeCpu* cpu, u8* mem) {{\n"
            head, matched, rest = source.partition(entry)
            if not matched:
                continue
            body, end, tail = rest.partition("\n}\n")
            if not end:
                raise ValueError(f"Missing Echoes function body for {address}")
            if action in ("turn", "strafe"):
                body = (
                    f"    extern bool dr_native_echoes_mouse_{action}(DrNativeCpu*,u8*,u32,u64);\n"
                    f"    if (dr_native_echoes_mouse_{action}(cpu,mem,cpu->gpr[3],cpu->work)) return;\n"
                    + body
                )
            elif action == "aim":
                anchor = f'loc_{binding["aim_entry"]}: ;\n'
                body = replace_once(body, anchor, anchor +
                    "    { extern bool dr_native_echoes_mouse_aim(DrNativeCpu*,u8*,u32,u64);\n"
                    "      if (dr_native_echoes_mouse_aim(cpu,mem,r[31],work)) "
                    f'goto loc_{binding["aim_exit"]}; }}\n')
            elif action == "camera":
                # Mouse aim supplies an angle, so leave it in radians through
                # the pitch block and reuse the camera's final angle clamp.
                flag_read = ("    { u32 ea = r[30] + 0x000005F1u;\n"
                             "    u32 value = dr_native_memory_read(cpu,mem,ea,1,true, work);\n"
                             "    r[0] = value;\n    }\n")
                anchor = (flag_read +
                          "    cr = dr_native_compare(cr, xer, 0, r[0] < 0x00000000u, r[0] > 0x00000000u);\n"
                          "    if (dr_native_cond(cr, &ctr, 12, 2)) {\n    goto loc_801AF0B0;\n")
                gate = (
                    "    const bool mouse_aim = dr_native_echoes_mouse_camera(cpu,mem,r[30],work);\n"
                    "    if (mouse_aim) r[0] = 1;\n"
                )
                body = (
                    "    extern bool dr_native_echoes_mouse_camera(DrNativeCpu*,u8*,u32,u64);\n"
                    "    extern void dr_native_echoes_mouse_camera_bob(DrNativeCpu*,u8*,u32,u64);\n"
                ) + body
                body = replace_once(body, anchor, anchor.replace(flag_read, flag_read + gate))
                pitch_sum = "    f[28].lane[1] = f[28].lane[0] = (f32)(f[29].lane[0] + f[26].lane[0]);\n"
                body = replace_once(body, pitch_sum, pitch_sum + "    if (mouse_aim) goto loc_801AEFC8;\n")
                # The controller's jump and fall look-down assist replaces
                # the desired view direction. Keep the mouse aim it would overwrite.
                air_look = "loc_801AF26C: ;\n"
                body = replace_once(body, air_look, air_look + "    if (mouse_aim) goto loc_801AF3FC;\n")
                # The unassisted camera limits the rotation between two
                # directions per update. A half turn admits their full angle.
                rotation_limit = "loc_801AF5D0: ;\n"
                body = replace_once(body, rotation_limit, rotation_limit +
                    "    if (mouse_aim) f[28].lane[1] = f[28].lane[0] = 3.14159265358979323846f;\n")
                camera_bob = "loc_801B0120: ;\n"
                body = replace_once(body, camera_bob, camera_bob +
                    "    if (mouse_aim) dr_native_echoes_mouse_camera_bob(cpu,mem,r[1]+0x7A0u,work);\n")
            else:
                body = "    int mouse_visor_step = 0;\n" + body
                cycle = f'loc_{binding["visor_cycle_entry"]}: ;\n'
                body = replace_once(body, cycle, cycle +
                    "    { extern int dr_native_echoes_mouse_visor_cycle(DrNativeCpu*,u8*,u32,u64);\n"
                    "      mouse_visor_step = dr_native_echoes_mouse_visor_cycle(cpu,mem,r[26],work); }\n")
                # Reuse the game's own next/previous commands, which check
                # unlocked visors and run the regular transition.
                press_call = "    dr_native_80009BF0(cpu, mem); }\n"
                for direction, compare in (("next", ">"), ("previous", "<")):
                    anchor = f'    lr = DR_NATIVE_GUEST_PC(0x{binding[f"visor_{direction}_return"]}u);\n'
                    prefix, found, following = body.partition(anchor)
                    if not found:
                        raise ValueError(f"Missing Echoes visor {direction} command")
                    before, call, after_press = following.partition(press_call)
                    if not call or "    lr = " in before:
                        raise ValueError(f"The Echoes visor {direction} command changed")
                    body = prefix + found + before + (
                        "    dr_native_80009BF0(cpu, mem);\n"
                        f"    if (!cpu->resume && mouse_visor_step {compare} 0) cpu->gpr[3] = 1; }}\n"
                    ) + after_press
            source = head + entry + body + end + tail
            modified = True
            del branches[address]
        if modified:
            shard.write_text(source, encoding="utf-8")
        if not branches:
            return
    raise ValueError(f"Missing generated keyboard/mouse functions: {', '.join(branches)}")


def bind_hud_anchors(output: Path, binding: dict) -> None:
    widget_draws = [
        f"    dr_native_linked(cpu, DR_NATIVE_GUEST_PC(0x{address}u), target)(cpu, mem);\n"
        for address in ("80275BEC", "80275C54")
    ]
    radar_draw = "    dr_native_8012F3C0(cpu, mem); }\n"
    hud_draw = "    dr_native_80275B28(cpu, mem); }\n"
    cannon_draw = f"    dr_native_{binding['view_cannon']}(cpu, mem); }}\n"
    first_matrix_write = (
        "    dr_native_quant_store(cpu,mem,DR_NATIVE_GUEST_PC(0x8036C6FCu),ea,"
        "cpu->gqr[0],0,true, work,f[5]);\n"
    )
    second_matrix_write = (
        "    dr_native_quant_store(cpu,mem,DR_NATIVE_GUEST_PC(0x8036C700u),ea,"
        "cpu->gqr[0],0,true, work,f[4]);\n"
    )
    y_matrix_writes = [
        f"    dr_native_quant_store(cpu,mem,DR_NATIVE_GUEST_PC(0x{address}u),ea,"
        f"cpu->gqr[0],0,true, work,f[{reg}]);\n"
        for address, reg in (("8036C704", 3), ("8036C708", 2))
    ]
    functions = {
        binding["world_draw"]: (
            "    extern bool dr_native_echoes_begin_view_cannon(DrNativeCpu*,u8*,u64);\n"
            "    extern bool dr_native_netplay_view_framing(DrNativeCpu*,float,float,float);\n",
            [(cannon_draw,
              "    const bool framed_cannon = dr_native_echoes_begin_view_cannon(cpu,mem,work);\n"
              + cannon_draw.replace(" }\n", "\n") +
              "    if (framed_cannon) dr_native_netplay_view_framing(cpu,1.f,0.f,0.f); }\n")],
        ),
        binding["frame_draw"]: (
            "    const bool is_samus_hud = cpu->lr == DR_NATIVE_GUEST_PC(0x8006256Cu);\n"
            "    extern float dr_native_netplay_scoreboard_aspect(const DrNativeCpu*,bool*);\n"
            "    const bool is_scoreboard = cpu->lr == DR_NATIVE_GUEST_PC(0x80222714u) &&\n"
            "        dr_native_netplay_scoreboard_aspect(cpu,0) > 0.f;\n"
            "    const bool place_widgets = is_samus_hud || is_scoreboard;\n"
            "    extern u32 dr_native_echoes_hud_widget_anchor(DrNativeCpu*,u8*,u32,u32,u64,bool);\n"
            "    extern u32 dr_native_echoes_hud_draw_anchor(DrNativeCpu*,u32);\n",
            [(widget_draw,
              "    u32 previous_hud_anchor = 0;\n"
              "    if (place_widgets) previous_hud_anchor = dr_native_echoes_hud_draw_anchor(cpu,\n"
              "        dr_native_echoes_hud_widget_anchor(cpu,mem,r[28],r[30],work,is_scoreboard));\n"
              + widget_draw +
              "    if (place_widgets) dr_native_echoes_hud_draw_anchor(cpu,previous_hud_anchor);\n")
             for widget_draw in widget_draws],
        ),
        binding["samus_hud"]: (
            "    extern u32 dr_native_echoes_hud_set_anchor(u32);\n"
            "    extern u32 dr_native_echoes_hud_radar_anchor(void);\n"
            "    extern bool dr_native_echoes_hud_enter_frame(DrNativeCpu*,u8*,u32,u32,u64);\n"
            "    extern bool dr_native_echoes_hud_set_morph_ball(bool);\n",
            [(radar_draw,
              "    const u32 previous_hud_anchor = dr_native_echoes_hud_set_anchor(\n"
              "        dr_native_echoes_hud_radar_anchor());\n"
              "    dr_native_8012F3C0(cpu, mem);\n"
              "    dr_native_echoes_hud_set_anchor(previous_hud_anchor); }\n"),
             (hud_draw,
              "    const bool previous_morph_ball = dr_native_echoes_hud_enter_frame(cpu,mem,r[27],r[28],work);\n"
              "    dr_native_80275B28(cpu, mem);\n"
              "    dr_native_echoes_hud_set_morph_ball(previous_morph_ball); }\n")],
        ),
        binding["position_matrix"]: (
            "    DrNativeFloat hud_x01, hud_x23, hud_y01, hud_y23;\n"
            "    extern void dr_native_echoes_hud_position(DrNativeCpu*,u8*,u64,"
            "DrNativeFloat*,DrNativeFloat*,DrNativeFloat*,DrNativeFloat*,DrNativeFloat,DrNativeFloat);\n",
            [(first_matrix_write,
              "    hud_x01 = f[5]; hud_x23 = f[4];\n"
              "    hud_y01 = f[3]; hud_y23 = f[2];\n"
              "    if (lr == DR_NATIVE_GUEST_PC(0x802C2670u))\n"
              "        dr_native_echoes_hud_position(cpu,mem,work,&hud_x01,&hud_x23,&hud_y01,&hud_y23,f[1],f[0]);\n"
              + first_matrix_write.replace("work,f[5]", "work,hud_x01")),
             (second_matrix_write, second_matrix_write.replace("work,f[4]", "work,hud_x23")),
             (y_matrix_writes[0], y_matrix_writes[0].replace("work,f[3]", "work,hud_y01")),
             (y_matrix_writes[1], y_matrix_writes[1].replace("work,f[2]", "work,hud_y23"))],
        ),
    }
    for shard in output.glob("native_[0-9]*.c"):
        source = shard.read_text(encoding="utf-8")
        modified = False
        for address in tuple(functions):
            entry = f"static void dr_native_body_{address}(DrNativeCpu* cpu, u8* mem) {{\n"
            head, matched, rest = source.partition(entry)
            if not matched:
                continue
            body, end, tail = rest.partition("\n}\n")
            declarations, replacements = functions.pop(address)
            for before, after in replacements:
                if not end or body.count(before) != 1:
                    raise ValueError(f"The Echoes HUD binding changed at {address}")
                body = body.replace(before, after)
            source = head + entry + declarations + body + end + tail
            modified = True
        if modified:
            shard.write_text(source, encoding="utf-8")
        if not functions:
            return
    raise ValueError(f"Missing generated HUD functions: {', '.join(functions)}")


def bind_native_frame_wait(output: Path, binding: dict) -> None:
    caller = int(binding["caller"], 0)
    call = int(binding["call"], 0)
    callee = int(binding["callee"], 0)
    entry = f"static void dr_native_body_{caller:08X}(DrNativeCpu* cpu, u8* mem) {{\n"
    guest_call = f"    dr_native_{callee:08X}(cpu, mem); }}"
    for shard in output.glob("native_[0-9]*.c"):
        source = shard.read_text(encoding="utf-8")
        head, matched, rest = source.partition(entry)
        if not matched:
            continue
        body, end, tail = rest.partition("\n}\n")
        call_index = body.find(guest_call)
        link = f"    lr = DR_NATIVE_GUEST_PC(0x{call + 4:08X}u);"
        if not end or body.count(guest_call) != 1 or link not in body[:call_index]:
            raise ValueError("The verified frame-end yield call changed")
        replacement = (
            "    extern bool dr_native_wait_frame_slot(DrNativeCpu*,u32,u32,u32,u32,u64);\n"
            f"    const u64 started = ((u64)r[{binding['start_high_register']}] << 32)"
            f" | r[{binding['start_low_register']}];\n"
            f"    if (!dr_native_wait_frame_slot(cpu,DR_NATIVE_GUEST_PC(0x{call:08X}u),"
            f"{binding['run_queue']}u,{binding['pending']}u,{binding['aborted']}u,started))\n"
            f"        dr_native_{callee:08X}(cpu, mem); }}"
        )
        body = body.replace(guest_call, replacement)
        shard.write_text(head + matched + body + end + tail, encoding="utf-8")
        return
    raise ValueError("The verified frame-end wait function is missing")



def prepare_math_shard(dol: Path, source: Path, output: Path, *, skinning: bool = False) -> None:
    """Bind title and SDK geometry routines present in a G2ME01 rev 0 shard."""
    from common import digest

    if digest(dol) != PROFILE["dol_sha256"]:
        raise ValueError("Native title bindings require the original G2ME01 rev 0 DOL")
    text = source.read_text(encoding="utf-8")
    header = '#include "../generated.h"'
    entries = {
        "802F84C0": ("frustum", "echoes_test_planes(ctx, false)"),
        "80302498": ("frustum", "echoes_test_planes(ctx, true)"),
        "802C8E30": ("transform", "echoes_multiply_transforms(ctx, false)"),
        "8036D400": ("transform", "echoes_multiply_transforms(ctx, true)"),
        "802BC4F0": ("surface", "echoes_submit_current_surface(ctx)"),
    }
    if skinning:
        entries = {"80310118": ("skinning", "echoes_build_model_skin(ctx)")}
    matches = [(f"label_{pc}:\n", helper, call) for pc, (helper, call) in entries.items()
               if f"label_{pc}:\n" in text]
    if source.resolve() == output.resolve() or not matches or text.count(header) != 1:
        raise ValueError("Expected a separate output and a matching RecompCore shard")
    if any(text.count(entry) != 1 or call in text for entry, _, call in matches):
        raise ValueError("Expected unmodified native entries")
    helpers = sorted({helper for _, helper, _ in matches})
    includes = [(ROOT / "runtime" / f"recompcore_{helper}.inc").read_text(encoding="utf-8")
                for helper in helpers]
    text = text.replace(header, "\n".join([header, *includes]))
    for entry, _, call in matches:
        text = text.replace(entry, entry + f"    if ({call}) return;\n")
    with output.open("x", encoding="utf-8", newline="\n") as stream:
        stream.write(text)



def after_dol(output,profile,options):
    aspect=profile['display_pixel_aspect_address']
    match_adaptive_camera_frustum(output,profile['adaptive_camera_frustum'],aspect)
    fit_netplay_world(output)
    match_adaptive_split_gui(output,profile['adaptive_split_gui'],aspect)
    fit_front_end_camera(output,profile['adaptive_front_end'],aspect)
    hide_single_player_label(output,profile['hide_single_player'],profile['adaptive_front_end']['front_end_active'])
    bind_keyboard_mouse(output,profile['keyboard_mouse'])
    bind_hud_anchors(output,profile['hud_anchors'])
    if options.get('native_frame_wait'):bind_native_frame_wait(output,profile['native_frame_wait'])

def after_rel(output,original,profile):
    if original.stem==profile['multiplayer_arena_unlock']['module']:
        enable_default_multiplayer_arenas(original,output,profile['multiplayer_arena_unlock'])
    if original.stem==profile['hide_single_player']['module']:
        hide_single_player_node(output,profile['hide_single_player'])
