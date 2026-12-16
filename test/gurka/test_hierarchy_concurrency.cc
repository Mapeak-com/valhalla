#include "baldr/graphreader.h"
#include "baldr/tilehierarchy.h"
#include "gurka.h"
#include "test.h"

#include <gtest/gtest.h>

using namespace valhalla;
using namespace valhalla::baldr;

namespace {

// Builds the map's tiles with the given number of threads and returns a reader over them
gurka::map
build(const gurka::nodelayout& layout, const gurka::ways& ways, const std::string& concurrency) {
  return gurka::buildtiles(layout, ways, {}, {},
                           "test/data/gurka_hierarchy_concurrency_" + concurrency,
                           {{"mjolnir.concurrency", concurrency}});
}

} // namespace

// The hierarchy builder forms the tiles of each level on several threads: the tiles must come out
// the same as when they are formed one at a time
TEST(HierarchyConcurrency, SameTilesOnAnyNumberOfThreads) {
  // 10 km cells, so the roads cross several tiles of every level
  constexpr double gridsize = 10000;

  const std::string ascii_map = R"(
      A-----B-----C-----D-----E
      |     |     |     |     |
      F-----G-----H-----I-----J
      |     |     |     |     |
      K-----L-----M-----N-----O
  )";
  const gurka::ways ways = {
      {"ABCDE", {{"highway", "motorway"}}},    {"FGHIJ", {{"highway", "primary"}}},
      {"KLMNO", {{"highway", "residential"}}}, {"AFK", {{"highway", "secondary"}}},
      {"BGL", {{"highway", "tertiary"}}},      {"CHM", {{"highway", "trunk"}}},
      {"DIN", {{"highway", "residential"}}},   {"EJO", {{"highway", "secondary"}}},
  };
  const auto layout = gurka::detail::map_to_coordinates(ascii_map, gridsize, {-77.0, 38.5});

  const auto serial = build(layout, ways, "1");
  const auto parallel = build(layout, ways, "4");
  GraphReader serial_reader(serial.config.get_child("mjolnir"));
  GraphReader parallel_reader(parallel.config.get_child("mjolnir"));

  const auto tiles = serial_reader.GetTileSet();
  ASSERT_EQ(tiles, parallel_reader.GetTileSet());
  for (const auto& level : TileHierarchy::levels()) {
    const auto count = std::count_if(tiles.begin(), tiles.end(), [&](const GraphId& tile) {
      return tile.level() == level.level;
    });
    EXPECT_GT(count, 1) << "level " << int(level.level) << " should span several tiles";
  }

  for (const auto& tile_id : tiles) {
    auto expected = serial_reader.GetGraphTile(tile_id);
    auto actual = parallel_reader.GetGraphTile(tile_id);
    ASSERT_EQ(expected->header()->nodecount(), actual->header()->nodecount()) << tile_id;
    ASSERT_EQ(expected->header()->directededgecount(), actual->header()->directededgecount())
        << tile_id;
    ASSERT_EQ(expected->header()->transitioncount(), actual->header()->transitioncount()) << tile_id;

    for (uint32_t i = 0; i < expected->header()->nodecount(); ++i) {
      const auto* a = expected->node(i);
      const auto* b = actual->node(i);
      EXPECT_EQ(a->latlng(expected->header()->base_ll()), b->latlng(actual->header()->base_ll()));
      EXPECT_EQ(a->edge_index(), b->edge_index());
      EXPECT_EQ(a->edge_count(), b->edge_count());
      EXPECT_EQ(a->transition_index(), b->transition_index());
      EXPECT_EQ(a->transition_count(), b->transition_count());
    }
    for (uint32_t i = 0; i < expected->header()->directededgecount(); ++i) {
      const auto* a = expected->directededge(i);
      const auto* b = actual->directededge(i);
      EXPECT_EQ(a->endnode(), b->endnode());
      EXPECT_EQ(a->length(), b->length());
      EXPECT_EQ(a->classification(), b->classification());
      EXPECT_EQ(a->is_shortcut(), b->is_shortcut());
    }
    for (uint32_t i = 0; i < expected->header()->transitioncount(); ++i) {
      EXPECT_EQ(expected->transition(i)->endnode(), actual->transition(i)->endnode());
    }
  }
}
