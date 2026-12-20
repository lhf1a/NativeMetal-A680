# SPDX-License-Identifier: BSD-2-Clause-Patent
"""Recompile only the pinned Mesa RA objects. No modification to shared inputs."""
import hashlib
import json
from pathlib import Path
import shlex

HERE = Path(__file__).resolve().parent
PINS = {
    "ir3_spill.c": "f6ec0c9214f9677671bf0074db22bb15e5e73ca86bae0db1f91acc3c5b11d5a3",
    "ir3_ra.c": "b2c4f273dc96d79afd16f2e98c974633281331048cf5606774323967d649f506",
}

def overlay(src, name):
    path = src / "src/freedreno/ir3" / name
    data = path.read_bytes()
    if hashlib.sha256(data).hexdigest() != PINS[name]:
        raise RuntimeError(f"review Mesa RA overlay: {name}")
    s = data.decode()
    def sub(a, b):
        nonlocal s
        if s.count(a) != 1:
            raise RuntimeError("unexpected Mesa site: "+a[:48])
        s = s.replace(a, b)
    sub('#include "ir3_shader.h"', '#include "ir3_shader.h"\n#include "live-budget.inc"')
    if name == "ir3_ra.c":
        sub("   struct ir3_liveness *live = ir3_calc_liveness(ctx, v->ir);",
            """   if (!spx_live_fits(v->ir))
      goto fail;
   struct ir3_liveness *live = ir3_calc_liveness(ctx, v->ir);""")
        sub("      IR3_PASS(v->ir, ir3_spill, v, &live, &limit_pressure);",
            """      if (!IR3_PASS(v->ir, ir3_spill, v, &live, &limit_pressure))
         goto fail;""")
        sub("      assert(max_pressure.full <= limit_pressure.full &&",
            """      if (max_pressure.full > limit_pressure.full ||
          max_pressure.half > limit_pressure.half)
         goto fail;
      assert(max_pressure.full <= limit_pressure.full &&""")
        return s
    sub("struct ra_spill_block_state {", '#include "spill-live.inc"\n\nstruct ra_spill_block_state {')
    sub("   unsigned *next_use_end;\n   unsigned *next_use_start;",
        "   struct spx_boundary end, start;")
    sub("unsigned *tmp_next_use)\n{", "unsigned *tmp_next_use, bool *valid)\n{")
    sub("""   memcpy(tmp_next_use, state->next_use_end,
          ctx->live->definitions_count * sizeof(*tmp_next_use));""",
        """   memset(tmp_next_use, 0xff, ctx->live->definitions_count * sizeof(*tmp_next_use));
   for (unsigned i = 0; i < state->end.count; ++i)
      tmp_next_use[state->end.v[i].name] = state->end.v[i].distance;""")
    sub("""   memcpy(state->next_use_start, tmp_next_use,
          ctx->live->definitions_count * sizeof(*tmp_next_use));""",
        """   for (unsigned i = 0; i < state->start.count; ++i)
      state->start.v[i].distance = tmp_next_use[state->start.v[i].name];""")
    begin = s.index("      for (unsigned j = 0; j < ctx->live->definitions_count; j++) {")
    end = s.index("      foreach_instr (phi", begin)
    s = s[:begin]+"""      for (unsigned j = 0; j < state->start.count; ++j) {
         const struct spx_distance d = state->start.v[j];
         progress |= spx_relax(&pred_state->end, d.name, d.distance, block_distance, valid);
      }

"""+s[end:]
    begin = s.index("         if (phi->dsts[0]->next_use < UINT_MAX")
    end = s.index("      }\n   }\n\n   return progress;", begin)
    s = s[:begin]+"""         progress |= spx_relax(&pred_state->end, src, phi->dsts[0]->next_use,
                               block_distance, valid);
"""+s[end:]
    begin = s.index("static void\ncompute_next_distance(")
    end = s.index("   foreach_block (block, &ir->block_list)", begin)
    s = s[:begin]+"""static bool
compute_next_distance(struct ra_spill_ctx *ctx, struct ir3 *ir)
{
   const unsigned cap = (64u * 1024u * 1024u) / sizeof(struct spx_distance);
   unsigned left = cap;
   bool valid = true;
   for (unsigned i = 0; i < ctx->live->block_count; i++) {
      struct ra_spill_block_state *b = &ctx->blocks[i];
      if (!spx_boundary_init(ctx, &b->start, ctx->live->live_in[i], ctx->live->definitions_count, &left) ||
          !spx_boundary_init(ctx, &b->end, ctx->live->live_out[i], ctx->live->definitions_count, &left))
         return false;
   }
   if (getenv("NM_SPX_TRACE_BATCH"))
      fprintf(stderr, "SPX sparse RA blocks=%u defs=%u bytes=%zu dense=%llu\\n",
              ctx->live->block_count, ctx->live->definitions_count,
              (cap-left)*sizeof(struct spx_distance),
              8ull*ctx->live->block_count*ctx->live->definitions_count);

"""+s[end:]
    sub("""   bool progress = true;
   while (progress) {
      progress = false;
      foreach_block_rev (block, &ir->block_list) {
         progress |= compute_block_next_distance(ctx, block, tmp_next_use);
      }
   }
}""", """   if (!tmp_next_use)
      return false;
   bool progress = true;
   unsigned rounds = 0;
   while (progress && valid) {
      if (++rounds > ctx->live->block_count + 1)
         return false;
      progress = false;
      foreach_block_rev (block, &ir->block_list) {
         progress |= compute_block_next_distance(ctx, block, tmp_next_use, &valid);
      }
   }
   return valid;
}""")
    sub("ctx->blocks[block->index].next_use_start[def->name];",
        "spx_find(&ctx->blocks[block->index].start, def->name)->distance;")
    # Free distances, interval scratch and remap tables before allocating
    # the larger after-spill live-in/out bitsets. No spill_ctx pointers
    # are needed for recomputing liveness or for fixing merge sets.
    sub("   *live = ir3_calc_liveness(mem_ctx, ir);",
        """   v->pvtmem_size = ctx->spill_slot;
   ralloc_free(ctx);
   if (!spx_live_fits(ir))
      return false;
   *live = ir3_calc_liveness(mem_ctx, ir);""")
    sub("   v->pvtmem_size = ctx->spill_slot;\n   ralloc_free(ctx);\n\n   return true;",
        "   return true;")
    sub("   compute_next_distance(ctx, ir);",
        """   if (!compute_next_distance(ctx, ir)) {
      ralloc_free(ctx);
      return false;
   }""")
    return s

def compile_ra(w,src,build,base,run):
    # Consume include paths and defines only. No commands or output paths
    # from compile_commands.json are executed or reused.
    records = json.loads((build/"compile_commands.json").read_bytes())
    result=[]
    for name in PINS:
        [rec]=[r for r in records if r["file"].endswith("/freedreno/ir3/"+name)]
        opts=[]
        for a in shlex.split(rec["command"]):
            if a.startswith("-D"):
                opts.append(a)
            if a.startswith("-I"):
                inc=(build/a[2:]).resolve()
                if not (inc.is_relative_to(src) or inc.is_relative_to(build)):
                    raise RuntimeError(f"unexpected include {inc}")
                opts.extend(["-I",inc])
        c=w/name
        c.write_text(overlay(src,name))
        o=w/(name+".o")
        run(["clang",*base[1:],"-std=c11","-O3","-fvisibility=hidden","-fPIC",
             "-include",HERE/"arm64_only.h","-I",HERE,*opts,"-c",c,"-o",o])
        result.append(o)
    return result
