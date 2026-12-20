// SPDX-License-Identifier: MIT
// Count actual IR3 names and blocks both before RA and after spill, when
// parallel copies and phis have expanded beyond the NIR estimate.
static bool
spx_live_fits(struct ir3 *ir)
{
   uint64_t names = 1, blocks = 0;
   foreach_block (block, &ir->block_list) {
      ++blocks;
      foreach_instr (instr, &block->instr_list) {
         ra_foreach_dst (dst, instr) {
            ++names;
         }
      }
   }
   if (names > 1048576 || blocks > 65536)
      return false;
   const uint64_t bytes = 2 * blocks * BITSET_WORDS(names) * sizeof(BITSET_WORD);
   if (getenv("NM_SPX_TRACE_BATCH") && bytes > 1024 * 1024)
      fprintf(stderr, "SPX IR3 live blocks=%llu defs=%llu bitsetBytes=%llu\n",
              (unsigned long long)blocks,(unsigned long long)names,(unsigned long long)bytes);
   return bytes <= 112ull * 1024 * 1024;
}
