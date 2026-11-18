/*
  Stockfish, a UCI chess playing engine derived from Glaurung 2.1
  Copyright (C) 2004-2022 The Stockfish developers (see AUTHORS file)

  Stockfish is free software: you can redistribute it and/or modify
  it under the terms of the GNU General Public License as published by
  the Free Software Foundation, either version 3 of the License, or
  (at your option) any later version.

  Stockfish is distributed in the hope that it will be useful,
  but WITHOUT ANY WARRANTY; without even the implied warranty of
  MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
  GNU General Public License for more details.

  You should have received a copy of the GNU General Public License
  along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#ifndef TT_H_INCLUDED
#define TT_H_INCLUDED

#include "misc.h"
#include "types.h"

namespace Stockfish {

/// The number of key bits stored in a TTEntry (CMake option TT_KEY_BITS). A position matches an
/// entry if these low bits of its key match; the cluster is picked by the high bits. Fewer bits
/// give more entries per cluster but more false matches (hash collisions, which can give wrong
/// mate scores): 16 bits (official SF) 5 entries, 32 or 48 bits 4 entries (the same 16 bytes, so 48
/// checks the whole key with at least 2^16 clusters, i.e. Hash >= 4 MB), 64 bits 3 entries.
#ifndef TT_KEY_BITS
#define TT_KEY_BITS 16
#endif
static_assert(TT_KEY_BITS == 16 || TT_KEY_BITS == 32 || TT_KEY_BITS == 48 || TT_KEY_BITS == 64,
              "TT_KEY_BITS must be 16, 32, 48 or 64");

/// TTEntry struct is the transposition table entry (12, 16, 16 or 20 bytes), defined as below:
///
/// key        16 bit (bits 0-15)
/// depth       8 bit
/// generation  5 bit
/// pv node     1 bit
/// bound type  2 bit
/// move       32 bit (official SF: 16 bit)
/// value      16 bit
/// eval value 16 bit
/// key        16, 32 or 48 bit (bits 16-31, 16-47 or 16-63) if TT_KEY_BITS is 32, 48 or 64

struct TTEntry {

  Move  move()  const { return (Move )move32; }
  Value value() const { return (Value)value16; }
  Value eval()  const { return (Value)eval16; }
  Depth depth() const { return (Depth)depth8 + DEPTH_OFFSET; }
  bool is_pv()  const { return (bool)(genBound8 & 0x4); }
  Bound bound() const { return (Bound)(genBound8 & 0x3); }
  void save(Key k, Value v, bool pv, Bound b, Depth d, Move m, Value ev);

private:
  friend class TranspositionTable;

  // The stored key bits match those of k (the low 16 bits are compared first: they mostly differ)
  bool has_key(Key k) const {
    return key16 == (uint16_t)k
#if TT_KEY_BITS == 32
        && key16hi == (uint16_t)(k >> 16)
#elif TT_KEY_BITS >= 48
        && key32hi == (uint32_t)(k >> 16)
#endif
#if TT_KEY_BITS == 64
        && key16top == (uint16_t)(k >> 48)
#endif
        ;
  }

  void set_key(Key k) {
    key16 = (uint16_t)k;
#if TT_KEY_BITS == 32
    key16hi = (uint16_t)(k >> 16);
#elif TT_KEY_BITS >= 48
    key32hi = (uint32_t)(k >> 16);
#endif
#if TT_KEY_BITS == 64
    key16top = (uint16_t)(k >> 48);
#endif
  }

  uint16_t key16;
  uint8_t  depth8;
  uint8_t  genBound8;
  uint32_t move32;
  int16_t  value16;
  int16_t  eval16;
#if TT_KEY_BITS == 32
  uint16_t key16hi;
#elif TT_KEY_BITS >= 48
  uint32_t key32hi;
#endif
#if TT_KEY_BITS == 64
  uint16_t key16top;
#endif
};


/// A TranspositionTable is an array of Cluster, of size clusterCount. Each
/// cluster consists of ClusterSize number of TTEntry. Each non-empty TTEntry
/// contains information on exactly one position. The size of a Cluster should
/// divide the size of a cache line for best performance, as the cacheline is
/// prefetched when possible.

class TranspositionTable {

  // As many entries as fit in a cache line of 64 bytes (5, 4, 4 or 3)
  static constexpr int ClusterSize = int(64 / sizeof(TTEntry));

  struct alignas(64) Cluster { // padded to 64 bytes
    TTEntry entry[ClusterSize];
  };

  static_assert(sizeof(Cluster) == 64, "Unexpected Cluster size");

  // Constants used to refresh the hash table periodically
  static constexpr unsigned GENERATION_BITS  = 3;                                // nb of bits reserved for other things
  static constexpr int      GENERATION_DELTA = (1 << GENERATION_BITS);           // increment for generation field
  static constexpr int      GENERATION_CYCLE = 255 + (1 << GENERATION_BITS);     // cycle length
  static constexpr int      GENERATION_MASK  = (0xFF << GENERATION_BITS) & 0xFF; // mask to pull out generation number

public:
 ~TranspositionTable() { aligned_large_pages_free(table); }
  void new_search() { generation8 += GENERATION_DELTA; } // Lower bits are used for other things
  TTEntry* probe(const Key key, bool& found) const;
  int hashfull() const;
  void resize(size_t mbSize);
  void clear();

  TTEntry* first_entry(const Key key) const {
    return &table[mul_hi64(key, clusterCount)].entry[0];
  }

private:
  friend struct TTEntry;

  size_t clusterCount;
  Cluster* table;
  uint8_t generation8; // Size must be not bigger than TTEntry::genBound8
};

extern TranspositionTable TT;

} // namespace Stockfish

#endif // #ifndef TT_H_INCLUDED
