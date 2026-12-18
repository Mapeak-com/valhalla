#include "baldr/graphreader.h"
#include "gurka.h"
#include "mjolnir/util.h"

#include <gtest/gtest.h>

using namespace valhalla;
using namespace valhalla::baldr;

namespace {

const DirectedEdge* find_edge(GraphReader& reader,
                              const gurka::map& map,
                              const std::string& from,
                              const std::string& to) {
  return std::get<1>(gurka::findEdgeByNodes(reader, map.nodes, from, to));
}

} // namespace

TEST(ValidatedTiles, OpposingEdgesOfOverlappingRoads) {
  // Different ways between A and B, and two versions of the same way between B and C
  const std::string ascii_map = R"(
    A----B----C
  )";
  const gurka::ways ways = {{"AB", {{"highway", "residential"}, {"osm_id", "101"}}},
                            {"BA", {{"highway", "residential"}, {"osm_id", "102"}}},
                            {"BC", {{"highway", "residential"}, {"osm_id", "103"}}},
                            {"CB", {{"highway", "footway"}, {"osm_id", "103"}}}};
  const auto layout = gurka::detail::map_to_coordinates(ascii_map, 100);
  const auto map = gurka::buildtiles(layout, ways, {}, {}, "test/data/gurka_validated_tiles_overlap");
  GraphReader reader(map.config.get_child("mjolnir"));

  size_t count = 0;
  for (const auto& tile_id : reader.GetTileSet()) {
    const auto tile = reader.GetGraphTile(tile_id);
    for (uint32_t i = 0; i < tile->header()->directededgecount(); ++i, ++count) {
      const auto* edge = tile->directededge(i);
      const auto* opposing =
          tile->directededge(tile->node(edge->endnode())->edge_index() + edge->opp_index());
      EXPECT_EQ(opposing->edgeinfo_offset(), edge->edgeinfo_offset()) << i;
      EXPECT_EQ(opposing->forwardaccess(), edge->reverseaccess()) << i;
    }
  }
  EXPECT_EQ(count, 8);
}

TEST(ValidatedTiles, LeavesTile) {
  // A tile boundary passes between B and C
  const std::string ascii_map = R"(
    A----B----C----D
  )";
  const gurka::ways ways = {{"AB", {{"highway", "residential"}, {"motorcar", "yes"}}},
                            {"BC", {{"highway", "residential"}, {"motorcar", "yes"}}},
                            {"CD", {{"highway", "residential"}}}};
  const auto layout = gurka::detail::map_to_coordinates(ascii_map, 100, {-77.00866, 38.49});
  const auto map = gurka::buildtiles(layout, ways, {}, {}, "test/data/gurka_validated_tiles_leaves");
  GraphReader reader(map.config.get_child("mjolnir"));

  EXPECT_FALSE(find_edge(reader, map, "A", "B")->leaves_tile());
  EXPECT_FALSE(find_edge(reader, map, "B", "A")->leaves_tile());
  EXPECT_TRUE(find_edge(reader, map, "B", "C")->leaves_tile());
  EXPECT_TRUE(find_edge(reader, map, "C", "B")->leaves_tile());
  EXPECT_FALSE(find_edge(reader, map, "C", "D")->leaves_tile());
  EXPECT_FALSE(find_edge(reader, map, "D", "C")->leaves_tile());
}

TEST(ValidatedTiles, InternalInBothDirections) {
  // Cars go only from A to D, so before the validation only the direction from B to C is internal
  const std::string ascii_map = R"(
    C--B
    |  |
    |  |
    |  |
    |  |
    D  A
  )";
  const gurka::ways ways = {{"AB", {{"highway", "secondary"}, {"oneway", "yes"}}},
                            {"BC", {{"highway", "secondary"}}},
                            {"CD", {{"highway", "secondary"}, {"oneway", "yes"}}}};
  const auto layout = gurka::detail::map_to_coordinates(ascii_map, 5);
  const auto map =
      gurka::buildtiles(layout, ways, {}, {}, "test/data/gurka_validated_tiles_internal");
  GraphReader reader(map.config.get_child("mjolnir"));

  EXPECT_TRUE(find_edge(reader, map, "B", "C")->internal());
  EXPECT_TRUE(find_edge(reader, map, "C", "B")->internal());
  EXPECT_FALSE(find_edge(reader, map, "A", "B")->internal());
  EXPECT_FALSE(find_edge(reader, map, "C", "D")->internal());
}

TEST(ValidatedTiles, Density) {
  // 3 roads of 25 km in a tile of 66 square km
  const gurka::nodelayout layout = {{"A", {10.05, 85.01}}, {"B", {10.05, 85.235}},
                                    {"C", {10.10, 85.01}}, {"D", {10.10, 85.235}},
                                    {"E", {10.15, 85.01}}, {"F", {10.15, 85.235}}};
  const gurka::ways ways = {{"AB", {{"highway", "residential"}}},
                            {"CD", {{"highway", "residential"}}},
                            {"EF", {{"highway", "residential"}}}};
  const auto map = gurka::buildtiles(layout, ways, {}, {}, "test/data/gurka_validated_tiles_density");
  GraphReader reader(map.config.get_child("mjolnir"));

  const auto tile = reader.GetGraphTile(gurka::findNode(reader, map.nodes, "A"));
  EXPECT_EQ(tile->header()->density(), 2);
}

TEST(ValidatedTiles, RoadsThroughEmptyTile) {
  // The roads pass through the tile between the longitudes 10.25 and 10.5 without a node in it
  const gurka::nodelayout layout = {{"A", {10.2, 0.101}}, {"B", {10.6, 0.101}}, {"C", {10.2, 0.102}},
                                    {"D", {10.6, 0.102}}, {"E", {10.2, 0.103}}, {"F", {10.6, 0.103}}};
  const gurka::ways ways = {{"AB", {{"highway", "primary"}}},
                            {"CD", {{"highway", "residential"}}},
                            {"EF", {{"highway", "tertiary"}}}};
  using mjolnir::build_stats;
  const auto& stats = build_stats::get();
  const auto tiles_before = stats.count(build_stats::kCountTiles);
  const auto nodes_before = stats.count(build_stats::kCountNodes);
  const auto edges_before = stats.count(build_stats::kCountEdges);
  const auto map = gurka::buildtiles(layout, ways, {}, {}, "test/data/gurka_validated_tiles_empty",
                                     {{"mjolnir.concurrency", "1"}, {"mjolnir.dataset_id", "1234"}});
  GraphReader reader(map.config.get_child("mjolnir"));

  const auto edge_id = [&](const std::string& from, const std::string& to) {
    return std::get<0>(gurka::findEdgeByNodes(reader, map.nodes, from, to));
  };
  const auto empty_tile = reader.GetGraphTile(GraphId(519161, 2, 0));
  ASSERT_TRUE(empty_tile);
  EXPECT_EQ(empty_tile->header()->nodecount(), 0);
  EXPECT_EQ(empty_tile->header()->dataset_id(), 1234);

  // The roads cross the third of the 5 rows of bins, and the local roads are first in each bin
  const std::vector<GraphId> expected = {edge_id("C", "D"), edge_id("E", "F"), edge_id("A", "B")};
  for (size_t i = 0; i < kBinCount; ++i) {
    const auto bin = empty_tile->GetBin(i);
    EXPECT_EQ(std::vector<GraphId>(bin.begin(), bin.end()),
              i / kBinsDim == 2 ? expected : std::vector<GraphId>{})
        << "bin " << i;
  }

  // The empty tile is not counted
  EXPECT_EQ(reader.GetTileSet().size(), 5);
  EXPECT_EQ(stats.count(build_stats::kCountTiles) - tiles_before, 4);
  EXPECT_EQ(stats.count(build_stats::kCountNodes) - nodes_before, 6);
  EXPECT_EQ(stats.count(build_stats::kCountEdges) - edges_before, 6);
}
