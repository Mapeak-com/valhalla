#include "gurka.h"
#include "midgard/sequence.h"
#include "mjolnir/osmdata.h"
#include "mjolnir/osmway.h"
#include "mjolnir/util.h"
#include "test.h"

#include <gtest/gtest.h>

#include <filesystem>

using namespace valhalla;
using namespace valhalla::baldr;
using namespace valhalla::mjolnir;

TEST(ParseWays, LaterPartsKeepTheirOwnData) {
  const std::string workdir = "test/data/gurka_parse_ways";
  std::filesystem::remove_all(workdir);
  std::filesystem::create_directories(workdir);

  const std::string ascii_map = R"(
      A----B----C    D----E----F----G
                                    |\
                                    | \
                                    H--I
  )";
  const auto layout = gurka::detail::map_to_coordinates(ascii_map, 100);

  const gurka::ways first_ways = {
      {"AB",
       {{"highway", "primary"},
        {"osm_id", "1"},
        {"name", "Main Street"},
        {"ref", "A1"},
        {"maxheight", "4"}}},
      {"BC",
       {{"highway", "primary"},
        {"osm_id", "2"},
        {"name", "Second Street"},
        {"name:pronunciation", "first"}}},
  };
  const gurka::ways second_ways = {
      {"DE",
       {{"highway", "primary"},
        {"osm_id", "3"},
        {"turn:lanes:forward", "left|right"},
        {"name", "Second Street"}}},
      {"EF",
       {{"highway", "primary"},
        {"osm_id", "4"},
        {"name", "Main Street"},
        {"ref", "B2"},
        {"name:pronunciation", "second"},
        {"maxheight", "3.5"},
        {"maxspeed:conditional", "30 @ (Mo-Fr 07:00-09:00)"}}},
      {"FG", {{"highway", "residential"}, {"osm_id", "5"}, {"name", "Third Street"}}},
      {"GHIG", {{"highway", "residential"}, {"osm_id", "6"}, {"name", "Loop"}}},
  };
  const std::vector<std::string> input_files = {workdir + "/first.pbf", workdir + "/second.pbf"};
  gurka::detail::build_pbf(layout, first_ways, {}, {}, input_files[0]);
  gurka::detail::build_pbf(layout, second_ways, {}, {}, input_files[1]);

  for (const std::string concurrency : {"1", "4"}) {
    const auto config = test::make_config(workdir, {{"mjolnir.concurrency", concurrency}});
    ASSERT_TRUE(build_tile_set(config, input_files, BuildStage::kInitialize, BuildStage::kParseWays));

    const auto tile_dir = config.get<std::string>("mjolnir.tile_dir");
    OSMData osmdata{};
    ASSERT_TRUE(osmdata.read_from_temp_files(tile_dir));
    EXPECT_EQ(osmdata.osm_way_count, 6);
    EXPECT_EQ(osmdata.osm_way_node_count, 14);
    EXPECT_EQ(osmdata.max_way_id, 6);

    std::vector<OSMWay> ways;
    for (const auto& way : midgard::sequence<OSMWay>(tile_dir + "/ways.bin", false))
      ways.push_back(way);
    ASSERT_EQ(ways.size(), 6);

    const auto& names = osmdata.name_offset_map;
    const std::vector<std::string> expected_names = {"Main Street", "Second Street", "Second Street",
                                                     "Main Street", "Third Street",  "Loop"};
    const std::vector<std::string> expected_refs = {"A1", "", "", "B2", "", ""};
    for (size_t i = 0; i < ways.size(); ++i) {
      EXPECT_EQ(ways[i].way_id(), i + 1);
      EXPECT_EQ(names.name(ways[i].name_index_), expected_names[i]) << "way " << i + 1;
      EXPECT_EQ(names.name(ways[i].ref_index_), expected_refs[i]) << "way " << i + 1;
      EXPECT_EQ(names.name(ways[i].fwd_turn_lanes_index_), i == 2 ? "left|right" : "")
          << "way " << i + 1;
      EXPECT_EQ(ways[i].use(), i == 5 ? Use::kCuldesac : Use::kRoad) << "way " << i + 1;
    }

    size_t way_index = 0, shape_index = 0;
    for (const auto& way_node : midgard::sequence<OSMWayNode>(tile_dir + "/way_nodes.bin", false)) {
      if (shape_index == ways.at(way_index).node_count()) {
        ++way_index;
        shape_index = 0;
      }
      EXPECT_EQ(way_node.way_index, way_index);
      EXPECT_EQ(way_node.way_shape_node_index, shape_index++);
    }
    EXPECT_EQ(way_index, 5);

    ASSERT_EQ(osmdata.pronunciations.size(), 2);
    EXPECT_EQ(names.name(osmdata.pronunciations.find(2)->second.name_offset_), "first");
    EXPECT_EQ(names.name(osmdata.pronunciations.find(4)->second.name_offset_), "second");
    ASSERT_EQ(osmdata.access_restrictions.size(), 2);
    EXPECT_EQ(osmdata.access_restrictions.find(1)->second.value(), 400);
    EXPECT_EQ(osmdata.access_restrictions.find(4)->second.value(), 350);
    ASSERT_EQ(osmdata.conditional_speeds.size(), 1);
    EXPECT_EQ(osmdata.conditional_speeds.begin()->first, 4);
    EXPECT_EQ(osmdata.conditional_speeds.begin()->second.speed_, 30);
  }
}
