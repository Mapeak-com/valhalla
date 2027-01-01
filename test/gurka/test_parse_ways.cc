#include "gurka.h"
#include "midgard/sequence.h"
#include "mjolnir/osmaccess.h"
#include "mjolnir/osmdata.h"
#include "mjolnir/osmway.h"
#include "mjolnir/timeparsing.h"
#include "mjolnir/util.h"
#include "test.h"

#include <gtest/gtest.h>
#include <osmium/builder/attr.hpp>
#include <osmium/io/pbf_output.hpp>

#include <filesystem>
#include <string_view>

using namespace valhalla;
using namespace valhalla::baldr;
using namespace valhalla::mjolnir;

namespace {

using tags_t = std::map<std::string, std::string>;

// Parses one way for each set of tags, with ids from 1 up, half of them from a second file
struct TaggedWays {
  OSMData osmdata{};
  std::vector<OSMWay> ways;
  std::vector<OSMAccess> access;

  TaggedWays(const std::string& name, const std::vector<tags_t>& tags) {
    const std::string workdir = "test/data/gurka_parse_ways_" + name;
    std::filesystem::remove_all(workdir);
    std::filesystem::create_directories(workdir);

    const std::string nodes = "ABCDEFGHIJKLMNOPQRSTUVWXYZ";
    const auto layout = gurka::detail::map_to_coordinates(nodes, 100);
    gurka::ways files[2];
    size_t count = 0;
    for (size_t a = 0; a < nodes.size(); ++a) {
      for (size_t b = a + 1; b < nodes.size() && count < tags.size(); ++b, ++count) {
        auto way_tags = tags[count];
        way_tags.emplace("highway", "primary");
        way_tags.emplace("osm_id", std::to_string(count + 1));
        files[2 * count / tags.size()].emplace(std::string{nodes[a], nodes[b]}, way_tags);
      }
    }
    const std::vector<std::string> input_files = {workdir + "/first.pbf", workdir + "/second.pbf"};
    gurka::detail::build_pbf(layout, files[0], {}, {}, input_files[0]);
    gurka::detail::build_pbf(layout, files[1], {}, {}, input_files[1]);

    const auto config = test::make_config(workdir, {{"mjolnir.concurrency", "4"},
                                                    {"mjolnir.data_processing.allow_alt_name", "1"}});
    build_tile_set(config, input_files, BuildStage::kInitialize, BuildStage::kParseWays);
    const auto tile_dir = config.get<std::string>("mjolnir.tile_dir");
    osmdata.read_from_temp_files(tile_dir);
    for (const auto& way : midgard::sequence<OSMWay>(tile_dir + "/ways.bin", false))
      ways.push_back(way);
    for (const auto& way_access : midgard::sequence<OSMAccess>(tile_dir + "/access.bin", false))
      access.push_back(way_access);
  }
};

} // namespace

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

TEST(ParseWays, Pronunciations) {
  using Type = OSMLinguistic::Type;
  const std::vector<std::pair<const char*, Type>> names = {
      {"name", Type::kName},
      {"name:left", Type::kNameLeft},
      {"name:right", Type::kNameRight},
      {"name:forward", Type::kNameForward},
      {"name:backward", Type::kNameBackward},
      {"alt_name", Type::kAltName},
      {"alt_name:left", Type::kAltNameLeft},
      {"alt_name:right", Type::kAltNameRight},
      {"official_name", Type::kOfficialName},
      {"official_name:left", Type::kOfficialNameLeft},
      {"official_name:right", Type::kOfficialNameRight},
      {"tunnel:name", Type::kTunnelName},
      {"tunnel:name:left", Type::kTunnelNameLeft},
      {"tunnel:name:right", Type::kTunnelNameRight},
      {"ref", Type::kRef},
      {"ref:left", Type::kRefLeft},
      {"ref:right", Type::kRefRight},
      {"int_ref", Type::kRef},
      {"destination", Type::kDestination},
      {"destination:forward", Type::kDestinationForward},
      {"destination:backward", Type::kDestinationBackward},
      {"destination:ref", Type::kDestinationRef},
      {"destination:ref:to", Type::kDestinationRefTo},
      {"destination:street", Type::kDestinationStreet},
      {"destination:street:to", Type::kDestinationStreetTo},
      {"junction:ref", Type::kJunctionRef},
      {"junction:name", Type::kJunctionName},
  };
  const std::vector<std::pair<const char*, PronunciationAlphabet>> alphabets = {
      {":pronunciation", PronunciationAlphabet::kIpa},
      {":pronunciation:nt-sampa", PronunciationAlphabet::kNtSampa},
      {":pronunciation:katakana", PronunciationAlphabet::kKatakana},
      {":pronunciation:jeita", PronunciationAlphabet::kJeita},
  };

  std::vector<tags_t> tags;
  for (const auto& name : names) {
    for (const auto& alphabet : alphabets) {
      const std::string key = std::string(name.first) + alphabet.first;
      tags.push_back({{name.first, "written"}, {key, "spoken " + key}});
      tags.push_back({{name.first, "written"}});
    }
  }

  const TaggedWays parsed("pronunciations", tags);
  ASSERT_EQ(parsed.ways.size(), tags.size());
  size_t i = 0;
  for (const auto& name : names) {
    for (const auto& alphabet : alphabets) {
      const std::string key = std::string(name.first) + alphabet.first;
      EXPECT_TRUE(parsed.ways[i].has_pronunciation_tags()) << key;
      ASSERT_EQ(parsed.osmdata.pronunciations.count(i + 1), 1) << key;
      const auto& pronunciation = parsed.osmdata.pronunciations.find(i + 1)->second;
      EXPECT_EQ(pronunciation.key_.type_, static_cast<uint8_t>(name.second)) << key;
      EXPECT_EQ(pronunciation.key_.alpha_, static_cast<uint8_t>(alphabet.second)) << key;
      EXPECT_EQ(parsed.osmdata.name_offset_map.name(pronunciation.name_offset_), "spoken " + key);

      EXPECT_FALSE(parsed.ways[i + 1].has_pronunciation_tags()) << "after " << key;
      EXPECT_EQ(parsed.osmdata.pronunciations.count(i + 2), 0) << "after " << key;
      i += 2;
    }
  }
  EXPECT_TRUE(parsed.osmdata.langs.empty());
}

TEST(ParseWays, Texts) {
  const std::vector<std::pair<const char*, uint32_t (OSMWay::*)() const>> texts = {
      {"name", &OSMWay::name_index},
      {"name:left", &OSMWay::name_left_index},
      {"name:right", &OSMWay::name_right_index},
      {"name:forward", &OSMWay::name_forward_index},
      {"name:backward", &OSMWay::name_backward_index},
      {"alt_name", &OSMWay::alt_name_index},
      {"alt_name:left", &OSMWay::alt_name_left_index},
      {"alt_name:right", &OSMWay::alt_name_right_index},
      {"official_name", &OSMWay::official_name_index},
      {"official_name:left", &OSMWay::official_name_left_index},
      {"official_name:right", &OSMWay::official_name_right_index},
      {"tunnel:name", &OSMWay::tunnel_name_index},
      {"tunnel:name:left", &OSMWay::tunnel_name_left_index},
      {"tunnel:name:right", &OSMWay::tunnel_name_right_index},
      {"ref", &OSMWay::ref_index},
      {"ref:left", &OSMWay::ref_left_index},
      {"ref:right", &OSMWay::ref_right_index},
      {"int_ref:left", &OSMWay::int_ref_left_index},
      {"int_ref:right", &OSMWay::int_ref_right_index},
      {"level", &OSMWay::level_index},
      {"level:ref", &OSMWay::level_ref_index},
      {"turn:lanes:forward", &OSMWay::fwd_turn_lanes_index},
      {"turn:lanes:backward", &OSMWay::bwd_turn_lanes_index},
      {"guidance_view:jct:base:forward", &OSMWay::fwd_jct_base_index},
      {"guidance_view:jct:base:backward", &OSMWay::bwd_jct_base_index},
      {"guidance_view:jct:overlay:forward", &OSMWay::fwd_jct_overlay_index},
      {"guidance_view:jct:overlay:backward", &OSMWay::bwd_jct_overlay_index},
      {"guidance_view:signboard:base:forward", &OSMWay::fwd_signboard_base_index},
      {"guidance_view:signboard:base:backward", &OSMWay::bwd_signboard_base_index},
      {"destination", &OSMWay::destination_index},
      {"destination:forward", &OSMWay::destination_forward_index},
      {"destination:backward", &OSMWay::destination_backward_index},
      {"destination:ref", &OSMWay::destination_ref_index},
      {"destination:ref:to", &OSMWay::destination_ref_to_index},
      {"destination:int_ref", &OSMWay::destination_int_ref_index},
      {"destination:int_ref:to", &OSMWay::destination_int_ref_to_index},
      {"destination:street", &OSMWay::destination_street_index},
      {"destination:street:to", &OSMWay::destination_street_to_index},
      {"junction:ref", &OSMWay::junction_ref_index},
      {"junction:name", &OSMWay::junction_name_index},
  };
  std::vector<tags_t> tags;
  tags.reserve(texts.size());
  for (const auto& text : texts)
    tags.push_back({{text.first, std::string("text of ") + text.first}, {"name", ""}});

  const TaggedWays parsed("texts", tags);
  ASSERT_EQ(parsed.ways.size(), tags.size());
  for (size_t way = 0; way < texts.size(); ++way) {
    for (size_t text = 0; text < texts.size(); ++text) {
      EXPECT_EQ(parsed.osmdata.name_offset_map.name((parsed.ways[way].*texts[text].second)()),
                way == text ? std::string("text of ") + texts[text].first : "")
          << texts[text].first << " of the way with " << texts[way].first;
    }
  }
}

TEST(ParseWays, Languages) {
  const std::vector<tags_t> tags = {
      {{"name:nl", "Kerkstraat"}, {"name:nl:pronunciation", "kerk"}},
      {},
      {{"name:fr", "Rue Haute"}, {"name:fr:pronunciation", "rue"}},
      {{"destination:lang:de", "Aachen"}, {"destination:lang:de:pronunciation", "aachen"}},
      {{"int_ref:left", "E 1"},
       {"int_ref:left:nl", "E een"},
       {"int_ref:right", "E 2"},
       {"int_ref:right:fr", "E deux"}},
  };
  const TaggedWays parsed("languages", tags);
  const auto& names = parsed.osmdata.name_offset_map;
  ASSERT_EQ(parsed.ways.size(), tags.size());
  const std::vector<std::string> expected_name_langs = {";nl", "", ";fr", "", ""};
  const std::vector<std::string> expected_destination_langs = {"", "", "", "de", ""};
  for (size_t i = 0; i < tags.size(); ++i) {
    EXPECT_EQ(names.name(parsed.ways[i].name_lang_index()), expected_name_langs[i]) << i + 1;
    EXPECT_EQ(names.name(parsed.ways[i].destination_lang_index()), expected_destination_langs[i])
        << i + 1;
  }

  EXPECT_EQ(names.name(parsed.ways[4].int_ref_left_index()), "E 1;E een");
  EXPECT_EQ(names.name(parsed.ways[4].int_ref_left_lang_index()), ";nl");
  EXPECT_EQ(names.name(parsed.ways[4].int_ref_right_index()), "E 2;E deux");
  EXPECT_EQ(names.name(parsed.ways[4].int_ref_right_lang_index()), ";fr");

  // The languages of the pronunciations
  ASSERT_EQ(parsed.osmdata.langs.size(), 3);
  EXPECT_EQ(names.name(parsed.osmdata.langs.find(1)->second.name_offset_), "nl");
  EXPECT_EQ(names.name(parsed.osmdata.langs.find(3)->second.name_offset_), "fr");
  EXPECT_EQ(names.name(parsed.osmdata.langs.find(4)->second.name_offset_), "de");
}

TEST(ParseWays, Attributes) {
  using attributes_t = std::map<std::string_view, int>;
  const auto attributes = [](const OSMWay& way) {
    return attributes_t{
        {"speed", way.speed()},
        {"speed_limit", way.speed_limit()},
        {"truck_speed", way.truck_speed()},
        {"forward_lanes", way.forward_lanes()},
        {"backward_lanes", way.backward_lanes()},
        {"oneway", way.oneway()},
        {"oneway_reverse", way.oneway_reverse()},
        {"no_thru_traffic", way.no_thru_traffic()},
        {"bike_network", way.bike_network()},
        {"bike_forward", way.bike_forward()},
        {"bike_backward", way.bike_backward()},
        {"dismount", way.dismount()},
        {"use_sidepath", way.use_sidepath()},
        {"cyclelane_right", static_cast<int>(way.cyclelane_right())},
        {"cyclelane_left", static_cast<int>(way.cyclelane_left())},
        {"cyclelane_right_opposite", way.cyclelane_right_opposite()},
        {"cyclelane_left_opposite", way.cyclelane_left_opposite()},
        {"shoulder_right", way.shoulder_right()},
        {"shoulder_left", way.shoulder_left()},
        {"sidewalk_right", way.sidewalk_right()},
        {"sidewalk_left", way.sidewalk_left()},
        {"wheelchair_tag", way.wheelchair_tag()},
        {"wheelchair", way.wheelchair()},
        {"tunnel", way.tunnel()},
        {"bridge", way.bridge()},
        {"toll", way.toll()},
        {"sac_scale", static_cast<int>(way.sac_scale())},
        {"surface", static_cast<int>(way.surface())},
    };
  };
  const int dedicated = static_cast<int>(CycleLane::kDedicated);
  const int separated = static_cast<int>(CycleLane::kSeparated);
  const int dirt = static_cast<int>(Surface::kDirt);
  const int gravel = static_cast<int>(Surface::kGravel);
  const int path = static_cast<int>(Surface::kPath);
  const int hiking = static_cast<int>(SacScale::kHiking);

  // Each way has one kind of tag, and only the attributes of that tag differ from an untagged way
  struct Case {
    std::pair<const char*, const char*> tags[3];
    std::pair<const char*, int> attributes[3];
  };
  const std::vector<Case> cases = {
      {{{"maxspeed:practical", "41"}}, {{"speed", 41}}},
      {{{"maxspeed:advisory", "42"}}, {{"speed", 42}}},
      {{{"maxspeed", "43"}}, {{"speed", 43}, {"speed_limit", 43}}},
      {{{"maxspeed:hgv", "44"}}, {{"truck_speed", 44}}},
      {{{"lanes", "5"}, {"lanes:forward", "3"}, {"lanes:backward", "2"}},
       {{"forward_lanes", 3}, {"backward_lanes", 2}}},
      {{{"oneway", "yes"}}, {{"oneway", 1}, {"bike_backward", 0}}},
      {{{"oneway", "-1"}}, {{"oneway", 1}, {"oneway_reverse", 1}, {"bike_forward", 0}}},
      {{{"access", "destination"}}, {{"no_thru_traffic", 1}}},
      {{{"ncn", "yes"}}, {{"bike_network", kNcn}}},
      {{{"rcn_ref", "R1"}}, {{"bike_network", kRcn}}},
      {{{"lcn_ref", "L1"}}, {{"bike_network", kLcn}}},
      {{{"mtb", "yes"}}, {{"bike_network", kMcn}}},
      {{{"cycleway:right", "lane"}}, {{"cyclelane_right", dedicated}}},
      {{{"cycleway:left", "track"}}, {{"cyclelane_left", separated}}},
      {{{"cycleway:right", "opposite_lane"}},
       {{"cyclelane_right", dedicated}, {"cyclelane_right_opposite", 1}}},
      {{{"cycleway:left", "opposite_track"}},
       {{"cyclelane_left", separated}, {"cyclelane_left_opposite", 1}}},
      {{{"shoulder:right", "yes"}}, {{"shoulder_right", 1}}},
      {{{"shoulder:left", "yes"}}, {{"shoulder_left", 1}}},
      {{{"sidewalk", "right"}}, {{"sidewalk_right", 1}}},
      {{{"sidewalk", "left"}}, {{"sidewalk_left", 1}}},
      {{{"wheelchair", "yes"}}, {{"wheelchair_tag", 1}, {"wheelchair", 1}}},
      {{{"wheelchair", "no"}}, {{"wheelchair_tag", 1}}},
      {{{"tunnel", "yes"}}, {{"tunnel", 1}}},
      {{{"bridge", "yes"}}, {{"bridge", 1}}},
      {{{"toll", "yes"}}, {{"toll", 1}}},
      {{{"surface", "gravel"}}, {{"surface", gravel}}},
      {{{"sac_scale", "hiking"}}, {{"sac_scale", hiking}, {"surface", path}}},
      {{{"bicycle", "no"}}, {{"bike_forward", 0}, {"bike_backward", 0}}},
      {{{"bicycle", "dismount"}}, {{"dismount", 1}}},
      {{{"bicycle", "use_sidepath"}}, {{"use_sidepath", 1}}},
      {{{"bicycle", "no"}, {"mtb:scale", "0"}}, {{"surface", dirt}}},
      {{{"bicycle", "no"}, {"mtb:scale", "6"}},
       {{"bike_forward", 0}, {"bike_backward", 0}, {"surface", path}}},
      {{{"bicycle", "no"}, {"mtb:scale:uphill", "1"}}, {{"surface", gravel}}},
      {{{"bicycle", "no"}, {"mtb:scale:imba", "1"}}, {}},
      {{{"bicycle", "no"}, {"mtb:description", "steep"}}, {}},
  };
  std::vector<tags_t> tags = {{}};
  for (const auto& entry : cases) {
    tags.push_back({});
    for (const auto& [key, value] : entry.tags) {
      if (key)
        tags.back().emplace(key, value);
    }
    tags.push_back({});
  }

  const TaggedWays parsed("attributes", tags);
  ASSERT_EQ(parsed.ways.size(), tags.size());
  const auto untagged = attributes(parsed.ways[0]);
  for (size_t i = 0; i < cases.size(); ++i) {
    const auto& tag = *tags[2 * i + 1].rbegin();
    const std::string name = tag.first + "=" + tag.second;
    auto expected = untagged;
    for (const auto& [attribute, value] : cases[i].attributes) {
      if (attribute)
        expected[attribute] = value;
    }
    for (const auto& attribute : attributes(parsed.ways[2 * i + 1]))
      EXPECT_EQ(attribute.second, expected[attribute.first]) << attribute.first << " of " << name;
    for (const auto& attribute : attributes(parsed.ways[2 * i + 2]))
      EXPECT_EQ(attribute.second, untagged.at(attribute.first))
          << attribute.first << " after " << name;
  }
}

TEST(ParseWays, AccessTags) {
  const std::vector<std::pair<const char*, bool (OSMAccess::*)() const>> access_tags = {
      {"motorcar", &OSMAccess::auto_tag},
      {"hgv", &OSMAccess::truck_tag},
      {"bus", &OSMAccess::bus_tag},
      {"taxi", &OSMAccess::taxi_tag},
      {"foot", &OSMAccess::foot_tag},
      {"bicycle", &OSMAccess::bike_tag},
      {"moped", &OSMAccess::moped_tag},
      {"motorcycle", &OSMAccess::motorcycle_tag},
      {"motorroad", &OSMAccess::motorroad_tag},
  };
  std::vector<tags_t> tags;
  for (const auto& access_tag : access_tags) {
    tags.push_back({{access_tag.first, "yes"}});
    tags.push_back({});
  }

  const TaggedWays parsed("access", tags);
  ASSERT_EQ(parsed.access.size(), tags.size());
  for (size_t way = 0; way < tags.size(); ++way) {
    EXPECT_TRUE(parsed.ways[way].has_user_tags());
    EXPECT_EQ(parsed.access[way].way_id(), way + 1);
    for (size_t tag = 0; tag < access_tags.size(); ++tag) {
      EXPECT_EQ((parsed.access[way].*access_tags[tag].second)(), way == 2 * tag)
          << access_tags[tag].first << " of way " << way + 1;
    }
  }
}

TEST(ParseWays, AccessRestrictions) {
  constexpr auto kForward = AccessRestrictionDirection::kForward;
  constexpr auto kBackward = AccessRestrictionDirection::kBackward;
  struct Case {
    const char* tag;
    const char* value;
    struct {
      AccessType type;
      uint16_t modes;
      uint64_t value;
      AccessRestrictionDirection direction = AccessRestrictionDirection::kBoth;
    } restriction;
  };
  const std::string hours = "Mo-Fr 07:00-09:00";
  const uint64_t time = get_time_range(hours).at(0);
  const uint16_t motor_vehicles = kAutoAccess | kTruckAccess | kEmergencyAccess | kTaxiAccess |
                                  kBusAccess | kHOVAccess | kMopedAccess | kMotorcycleAccess;
  const uint16_t large_vehicles = kAutoAccess | kTruckAccess | kTaxiAccess | kBusAccess | kHOVAccess;
  const std::vector<Case> cases = {
      {"access:conditional", "no", {AccessType::kTimedDenied, kAllAccess, time}},
      {"motor_vehicle:conditional", "no", {AccessType::kTimedDenied, motor_vehicles, time}},
      {"motorcar:conditional",
       "yes",
       {AccessType::kTimedAllowed, kAutoAccess | kHOVAccess | kTaxiAccess, time}},
      {"bicycle:conditional", "no", {AccessType::kTimedDenied, kBicycleAccess, time}},
      {"foot:conditional",
       "no",
       {AccessType::kTimedDenied, kPedestrianAccess | kWheelchairAccess, time}},
      {"pedestrian:conditional",
       "no",
       {AccessType::kTimedDenied, kPedestrianAccess | kWheelchairAccess, time}},
      {"hgv:conditional", "destination", {AccessType::kDestinationAllowed, kTruckAccess, time}},
      {"moped:conditional", "no", {AccessType::kTimedDenied, kMopedAccess, time}},
      {"mofa:conditional", "no", {AccessType::kTimedDenied, kMopedAccess, time}},
      {"motorcycle:conditional", "no", {AccessType::kTimedDenied, kMotorcycleAccess, time}},
      {"psv:conditional", "no", {AccessType::kTimedDenied, kTaxiAccess | kBusAccess, time}},
      {"taxi:conditional", "no", {AccessType::kTimedDenied, kTaxiAccess, time}},
      {"bus:conditional", "no", {AccessType::kTimedDenied, kBusAccess, time}},
      {"hov:conditional", "no", {AccessType::kTimedDenied, kHOVAccess, time}},
      {"emergency:conditional", "no", {AccessType::kTimedDenied, kEmergencyAccess, time}},
      {"maxheight", "4.1", {AccessType::kMaxHeight, large_vehicles, 410}},
      {"maxwidth", "2.2", {AccessType::kMaxWidth, large_vehicles, 220}},
      {"maxlength", "12", {AccessType::kMaxLength, large_vehicles, 1200}},
      {"maxweight", "7.5", {AccessType::kMaxWeight, large_vehicles, 750}},
      {"maxaxleload", "6", {AccessType::kMaxAxleLoad, kTruckAccess, 600}},
      {"maxaxles", "3", {AccessType::kMaxAxles, kTruckAccess, 3}},
      {"hazmat", "no", {AccessType::kHazmat, kTruckAccess, 0}},
      {"maxheight:forward", "4.25", {AccessType::kMaxHeight, large_vehicles, 425, kForward}},
      {"maxheight:backward", "4.5", {AccessType::kMaxHeight, large_vehicles, 450, kBackward}},
      {"maxwidth:forward", "2.25", {AccessType::kMaxWidth, large_vehicles, 225, kForward}},
      {"maxwidth:backward", "2.5", {AccessType::kMaxWidth, large_vehicles, 250, kBackward}},
      {"maxlength:forward", "13", {AccessType::kMaxLength, large_vehicles, 1300, kForward}},
      {"maxlength:backward", "14", {AccessType::kMaxLength, large_vehicles, 1400, kBackward}},
      {"maxweight:forward", "8.5", {AccessType::kMaxWeight, large_vehicles, 850, kForward}},
      {"maxweight:backward", "9.5", {AccessType::kMaxWeight, large_vehicles, 950, kBackward}},
      {"hazmat:forward", "designated", {AccessType::kHazmat, kTruckAccess, 1, kForward}},
      {"hazmat:backward", "designated", {AccessType::kHazmat, kTruckAccess, 1, kBackward}},
  };
  std::vector<tags_t> tags;
  for (const auto& [tag, value, restriction] : cases) {
    const bool conditional = std::string_view(tag).ends_with(":conditional");
    tags.push_back({{tag, conditional ? value + (" @ (" + hours + ")") : value}});
    tags.push_back({});
  }

  const TaggedWays parsed("access_restrictions", tags);
  EXPECT_EQ(parsed.osmdata.access_restrictions.size(), cases.size());
  for (size_t i = 0; i < cases.size(); ++i) {
    const auto& [tag, value, expected] = cases[i];
    ASSERT_EQ(parsed.osmdata.access_restrictions.count(2 * i + 1), 1) << tag;
    const auto& restriction = parsed.osmdata.access_restrictions.find(2 * i + 1)->second;
    EXPECT_EQ(restriction.type(), expected.type) << tag;
    EXPECT_EQ(restriction.modes(), expected.modes) << tag;
    EXPECT_EQ(restriction.value(), expected.value) << tag;
    EXPECT_EQ(restriction.direction(), expected.direction) << tag;
  }
}

TEST(ParseWays, UnsortedInput) {
  using namespace osmium::builder::attr;
  const std::string workdir = "test/data/gurka_parse_ways_unsorted";
  std::filesystem::remove_all(workdir);
  std::filesystem::create_directories(workdir);
  const std::string input_file = workdir + "/unsorted.pbf";
  osmium::memory::Buffer buffer{1024, osmium::memory::Buffer::auto_grow::yes};
  for (const int id : {1, 3, 2})
    osmium::builder::add_way(buffer, _id(id), _nodes({1, 2}), _tag("highway", "primary"));
  osmium::io::Writer writer{osmium::io::File{input_file, "pbf"}};
  writer(std::move(buffer));
  writer.close();

  const auto config = test::make_config(workdir);
  GTEST_FLAG_SET(death_test_style, "threadsafe");
  EXPECT_DEATH(build_tile_set(config, {input_file}, BuildStage::kInitialize, BuildStage::kParseWays),
               "");
}
