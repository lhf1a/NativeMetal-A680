// SPDX-License-Identifier: MIT
// A680 overlay for Mesa ir3_spill.c. Dense tables cost 8*blocks*defs.
// Distance transfer is unchanged. Only a block's live boundary names
// can have finite distances there, including phi operands on each edge.
struct spx_distance { unsigned name, distance; };
struct spx_boundary {
   struct spx_distance *v;
   unsigned count;
};

static bool
spx_boundary_init(void *mem, struct spx_boundary *a, const BITSET_WORD *mask,
                  unsigned defs, unsigned *remaining)
{
   unsigned name, i = 0;
   BITSET_FOREACH_SET (name, mask, defs) {
      ++i;
   }
   if (i > *remaining)
      return false;
   *remaining -= i;
   a->count = i;
   if (!i)
      return true;
   a->v = ralloc_array(mem, struct spx_distance, i);
   if (!a->v)
      return false;
   i = 0;
   BITSET_FOREACH_SET (name, mask, defs) {
      a->v[i++] = (struct spx_distance){name, UINT_MAX};
   }
   return true;
}

static struct spx_distance *
spx_find(struct spx_boundary *a, unsigned name)
{
   unsigned lo = 0, hi = a->count;
   while (lo < hi) {
      unsigned mid = lo + (hi - lo) / 2;
      if (a->v[mid].name < name)
         lo = mid + 1;
      else
         hi = mid;
   }
   return lo < a->count && a->v[lo].name == name ? &a->v[lo] : NULL;
}

static bool
spx_relax(struct spx_boundary *end, unsigned name, unsigned value,
          unsigned delta, bool *valid)
{
   if (value == UINT_MAX || value >= UINT_MAX - delta)
      return false;
   struct spx_distance *d = spx_find(end, name);
   if (!d) {
      *valid = false;
      return false;
   }
   if (value + delta >= d->distance)
      return false;
   d->distance = value + delta;
   return true;
}
