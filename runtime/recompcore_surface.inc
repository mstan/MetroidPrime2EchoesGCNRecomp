// SPDX-License-Identifier: MIT
// G2ME01 rev 0. CCubeModel::DrawSurface, CCubeMaterial::SetCurrent and
// CGX::CallDisplayList share a fast return when the active material and
// channel state already match. Submit the resource from its surface header.
static bool echoes_surface_word(CPUState* cpu,u32 address,u32* value) {
    if ((address&3u) || !ppc_dispatch_poll_read_stable(cpu,address,4)) return false;
    *value=read_be32(cpu->ram+(address-GC_RAM_BASE));
    return true;
}

static bool echoes_submit_current_surface(CPUState* cpu) {
    if (cpu->exception || !cpu->ram || g_mem_write_journal || cpu->downcount>0) return false;
    const u32 model=cpu->gpr[3], sda=cpu->gpr[13];
    u32 surface, materialBase, materialIndex, offset=0;
    if (!echoes_surface_word(cpu,cpu->gpr[4],&surface) ||
        !ppc_dispatch_poll_read_stable(cpu,surface,32) || (surface&3u) ||
        !echoes_surface_word(cpu,model+0x4c,&materialBase)) return false;
    const u8* header=cpu->ram+(surface-GC_RAM_BASE);
    materialIndex=read_be32(header+12);
    if (materialIndex) {
        u32 table;
        if (!echoes_surface_word(cpu,model+0x48,&table) ||
            !echoes_surface_word(cpu,table+4u*(materialIndex-1u),&offset)) return false;
    }
    const u32 material=materialBase+offset;
    u32 active, mask, flags, mode, channels;
    if (!echoes_surface_word(cpu,sda-0x6264,&active) || active!=material ||
        !echoes_surface_word(cpu,sda-0x72b8,&mask) || !echoes_surface_word(cpu,material,&flags) ||
        (mask&flags) || !echoes_surface_word(cpu,sda-0x6268,&mode) || mode==2 ||
        !echoes_surface_word(cpu,sda-0x72b0,&channels) ||
        !ppc_dispatch_poll_read_stable(cpu,channels+0x4c,1) ||
        cpu->ram[channels+0x4c-GC_RAM_BASE]) return false;
    if (mode==1) {
        u32 view, previous;
        if (!echoes_surface_word(cpu,sda-0x6270,&view) ||
            !echoes_surface_word(cpu,sda-0x626c,&previous) || view!=previous) return false;
    }
    const u32 list=surface+((read_be32(header+28)+0x4fu)&~31u);
    const u32 size=read_be32(header+16)&0x7fffffffu;
    if (!ppc_dispatch_poll_read_stable(cpu,list,size)) return false;
    // Include the two eliminated wrapper epilogues. Leave the ordered GX call
    // itself to the shared sink, including its dirty-state and PE processing.
    const s64 cycles=97+(materialIndex?4:0)+(mode==1?8:(s32)mode>2?1:4);
    const s64 budget=cpu->cycle_budget<cpu->cycle_deadline_budget
        ? cpu->cycle_budget : cpu->cycle_deadline_budget;
    if (budget<cycles || cpu->downcount<cycles-budget) return false;
    cpu->gpr[3]=list;
    cpu->gpr[4]=size;
    cpu->pc=0x8036c528u;
    cpu->cycle_observation_suffix=0;
    cpu->downcount-=cycles;
    return true;
}
