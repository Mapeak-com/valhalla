#include "baldr/complexrestriction.h"
#include "baldr/graphreader.h"
#include "baldr/tilehierarchy.h"
#include "gurka.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <sstream>

using namespace valhalla;
using namespace valhalla::baldr;

namespace {

// Describes the edge's restrictions regardless of their order in the tile
std::vector<std::string>
describe_restrictions(const graph_tile_ptr& tile, bool forward, const GraphId& edge_id) {
  std::vector<std::string> result;
  for (const auto& restriction : tile->GetComplexRestrictions(forward, edge_id, kAllAccess)) {
    std::stringstream ss;
    ss << restriction.from_graphid() << " -> ";
    restriction.WalkVias([&ss](const GraphId* via) {
      ss << *via << " -> ";
      return WalkingVia::KeepWalking;
    });
    ss << restriction.to_graphid() << " type " << static_cast<int>(restriction.type()) << " modes "
       << restriction.modes();
    result.push_back(ss.str());
  }
  std::sort(result.begin(), result.end());
  return result;
}

} // namespace

// Restrictions are built and tiles are validated on several threads: the edges, restrictions and bins
// must come out the same as when the tiles are processed one at a time
TEST(RestrictionConcurrency, SameEdgesAndRestrictionsOnSeveralThreads) {
  // 10 km cells, so the roads cross several tiles of every level
  constexpr double gridsize = 10000;

  const std::string ascii_map = R"(
      A-----B-----C-----D-----E
      |     |     |     |     |
      F-----G-----H-----I-----J
      |     |     |     |     |
      K-----L-----M-----N-----O
  )";
  gurka::ways ways = {
      {"AFK", {{"highway", "secondary"}}}, {"BGL", {{"highway", "tertiary"}}},
      {"CHM", {{"highway", "trunk"}}},     {"DIN", {{"highway", "residential"}}},
      {"EJO", {{"highway", "secondary"}}},
  };
  gurka::relations relations;
  const std::vector<std::pair<std::string, std::string>> roads = {{"ABCDE", "primary"},
                                                                  {"FGHIJ", "secondary"},
                                                                  {"KLMNO", "residential"}};
  for (const auto& [road, highway] : roads) {
    for (size_t i = 0; i + 1 < road.size(); ++i)
      ways[road.substr(i, 2)] = {{"highway", highway}};
    for (size_t i = 0; i + 3 < road.size(); ++i) {
      const auto from = road.substr(i, 2), via = road.substr(i + 1, 2), to = road.substr(i + 2, 2);
      relations.push_back({{{gurka::way_member, from, "from"},
                            {gurka::way_member, via, "via"},
                            {gurka::way_member, to, "to"}},
                           {{"type", "restriction"}, {"restriction", "no_straight_on"}}});
      relations.push_back({{{gurka::way_member, to, "from"},
                            {gurka::way_member, via, "via"},
                            {gurka::way_member, from, "to"}},
                           {{"type", "restriction"}, {"restriction", "only_straight_on"}}});
    }
  }
  const auto layout = gurka::detail::map_to_coordinates(ascii_map, gridsize, {-77.0, 38.5});

  const auto build = [&](const std::string& concurrency) {
    return gurka::buildtiles(layout, ways, {}, relations,
                             "test/data/gurka_restriction_concurrency_" + concurrency,
                             {{"mjolnir.concurrency", concurrency}});
  };
  const auto serial = build("1");
  const auto parallel = build("4");
  GraphReader serial_reader(serial.config.get_child("mjolnir"));
  GraphReader parallel_reader(parallel.config.get_child("mjolnir"));

  const auto tiles = serial_reader.GetTileSet();
  ASSERT_EQ(tiles, parallel_reader.GetTileSet());

  std::vector<size_t> tile_counts(TileHierarchy::levels().size());
  std::vector<size_t> restriction_counts(TileHierarchy::levels().size());
  for (const auto& tile_id : tiles) {
    const auto expected = serial_reader.GetGraphTile(tile_id);
    const auto actual = parallel_reader.GetGraphTile(tile_id);
    ASSERT_EQ(expected->header()->end_offset(), actual->header()->end_offset()) << tile_id;
    ASSERT_EQ(expected->header()->directededgecount(), actual->header()->directededgecount())
        << tile_id;
    ++tile_counts[tile_id.level()];

    for (uint32_t i = 0; i < expected->header()->directededgecount(); ++i) {
      const GraphId edge_id(tile_id.tileid(), tile_id.level(), i);
      EXPECT_EQ(memcmp(expected->directededge(i), actual->directededge(i), sizeof(DirectedEdge)), 0)
          << edge_id;
      for (const bool forward : {true, false}) {
        const auto restrictions = describe_restrictions(expected, forward, edge_id);
        EXPECT_EQ(restrictions, describe_restrictions(actual, forward, edge_id)) << edge_id;
        restriction_counts[tile_id.level()] += restrictions.size();
      }
    }
    for (size_t i = 0; i < kBinCount; ++i) {
      const auto a = expected->GetBin(i);
      const auto b = actual->GetBin(i);
      EXPECT_TRUE(std::equal(a.begin(), a.end(), b.begin(), b.end())) << tile_id << " bin " << i;
    }
  }
  for (const auto& level : TileHierarchy::levels()) {
    EXPECT_GT(tile_counts[level.level], 1) << "level " << int(level.level);
    EXPECT_GT(restriction_counts[level.level], 0) << "level " << int(level.level);
  }
}
