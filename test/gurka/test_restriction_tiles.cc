#include "baldr/complexrestriction.h"
#include "baldr/graphreader.h"
#include "gurka.h"

#include <gtest/gtest.h>

#include <algorithm>
#include <map>

using namespace valhalla;
using namespace valhalla::baldr;

namespace {

using names_t = std::vector<std::string>;

// Looks up complex restrictions in the tiles and describes them by the names of their edges
class Restrictions {
public:
  Restrictions(const gurka::map& map, const names_t& edges)
      : reader_(map.config.get_child("mjolnir")) {
    for (const auto& edge : edges) {
      for (const auto& name : {edge, std::string(edge.rbegin(), edge.rend())})
        ids_[name] = std::get<0>(
            gurka::findEdgeByNodes(reader_, map.nodes, name.substr(0, 1), name.substr(1, 1)));
    }
    for (const auto& [name, id] : ids_)
      names_[id] = name;
  }

  GraphId id(const std::string& edge) const {
    return ids_.at(edge);
  }

  std::vector<ComplexRestriction> at(const std::string& edge, bool forward) {
    std::vector<ComplexRestriction> result;
    const auto tile = reader_.GetGraphTile(id(edge));
    for (const auto& restriction : tile->GetComplexRestrictions(forward, id(edge), kAllAccess))
      result.push_back(restriction);
    return result;
  }

  names_t all(bool forward) {
    names_t result;
    for (const auto& edge : ids_) {
      const auto tile = reader_.GetGraphTile(edge.second);
      for (const auto& restriction : tile->GetComplexRestrictions(forward, edge.second, kAllAccess)) {
        std::string description = names_.at(restriction.from_graphid());
        restriction.WalkVias([&](const GraphId* via) {
          description += " " + names_.at(*via);
          return WalkingVia::KeepWalking;
        });
        result.push_back(description + " " + names_.at(restriction.to_graphid()));
      }
    }
    std::sort(result.begin(), result.end());
    return result;
  }

  names_t with(bool (*flag)(const DirectedEdge*)) {
    names_t result;
    for (const auto& edge : ids_) {
      if (flag(reader_.directededge(edge.second)))
        result.push_back(edge.first);
    }
    return result;
  }

private:
  GraphReader reader_;
  std::map<std::string, GraphId> ids_;
  std::map<GraphId, std::string> names_;
};

bool starts_restriction(const DirectedEdge* edge) {
  return edge->start_restriction();
}
bool ends_restriction(const DirectedEdge* edge) {
  return edge->end_restriction();
}
bool is_part_of_restriction(const DirectedEdge* edge) {
  return edge->part_of_complex_restriction();
}

gurka::relation restriction(const std::string& type,
                            const std::string& from,
                            const std::string& via,
                            const std::string& to,
                            const std::string& key = "restriction") {
  return {{{gurka::way_member, from, "from"},
           {via.size() > 1 ? gurka::way_member : gurka::node_member, via, "via"},
           {gurka::way_member, to, "to"}},
          {{"type", "restriction"}, {key, type}}};
}

// A tile boundary of all levels but 0 passes between the columns 7 and 8 of the map
gurka::map build(const std::string& name,
                 const std::string& ascii_map,
                 const gurka::ways& ways,
                 const gurka::relations& relations) {
  const auto layout = gurka::detail::map_to_coordinates(ascii_map, 100, {-77.00866, 38.49});
  return gurka::buildtiles(layout, ways, {}, relations, "test/data/gurka_restriction_tiles_" + name);
}
} // namespace

TEST(RestrictionTiles, FromAndToInDifferentTiles) {
  const std::string ascii_map = R"(
    A----B----C----D
  )";
  const gurka::ways ways = {{"AB", {{"highway", "residential"}}},
                            {"BC", {{"highway", "residential"}}},
                            {"CD", {{"highway", "residential"}}}};
  const auto map = build("no", ascii_map, ways, {restriction("no_straight_on", "AB", "BC", "CD")});
  Restrictions restrictions(map, {"AB", "BC", "CD"});

  ASSERT_NE(restrictions.id("BC").tile_base(), restrictions.id("CB").tile_base());
  EXPECT_EQ(restrictions.all(true), names_t({"AB BC CD"}));
  EXPECT_EQ(restrictions.all(false), names_t({"BA CB DC"}));
  EXPECT_EQ(restrictions.with(starts_restriction), names_t({"BA"}));
  EXPECT_EQ(restrictions.with(ends_restriction), names_t({"CD"}));
}

TEST(RestrictionTiles, OnlyRestrictionInDifferentTiles) {
  const std::string ascii_map = R"(
         F         E
         |         |
    A----B----C----D----G
         |    |
         I    H
  )";
  gurka::ways ways;
  for (const auto* way : {"AB", "BC", "CD", "BF", "DE", "DG", "CH", "BI"})
    ways[way] = {{"highway", "residential"}};
  const auto map =
      build("only", ascii_map, ways, {restriction("only_straight_on", "AB", "BC", "CD")});
  Restrictions restrictions(map, {"AB", "BC", "CD", "BF", "DE", "DG", "CH", "BI"});

  // All the other turns at both ends of the via way are restricted
  ASSERT_NE(restrictions.id("BC").tile_base(), restrictions.id("CB").tile_base());
  EXPECT_EQ(restrictions.all(true), names_t({"AB BA", "AB BC CB", "AB BC CH", "AB BF", "AB BI"}));
  EXPECT_EQ(restrictions.all(false), names_t({"BA AB", "BA CB BC", "BA CB HC", "BA FB", "BA IB"}));
  EXPECT_EQ(restrictions.with(starts_restriction), names_t({"BA"}));
  EXPECT_EQ(restrictions.with(ends_restriction), names_t({"BA", "BF", "BI", "CB", "CH"}));
  EXPECT_EQ(restrictions.with(is_part_of_restriction),
            names_t({"AB", "BA", "BC", "CB", "CD", "DC", "FB", "HC", "IB"}));
}

TEST(RestrictionTiles, OnlyRestrictionWithRoadsOfOtherLevels) {
  const std::string ascii_map = R"(
         F    E
         |    |
    A----B----C----D
  )";
  const gurka::ways ways = {{"AB", {{"highway", "primary"}}},
                            {"BC", {{"highway", "primary"}}},
                            {"CD", {{"highway", "primary"}}},
                            {"BF", {{"highway", "residential"}}},
                            {"CE", {{"highway", "residential"}}}};
  const auto map =
      build("levels", ascii_map, ways, {restriction("only_straight_on", "AB", "BC", "CD")});
  Restrictions restrictions(map, {"AB", "BC", "CD", "BF", "CE"});

  ASSERT_NE(restrictions.id("BC").level(), restrictions.id("BF").level());
  EXPECT_EQ(restrictions.all(true), names_t({"AB BA", "AB BC CB", "AB BC CE", "AB BF"}));
  EXPECT_EQ(restrictions.all(false), names_t({"BA AB", "BA CB BC", "BA CB EC", "BA FB"}));
  EXPECT_EQ(restrictions.with(ends_restriction), names_t({"BA", "BF", "CB", "CE"}));
}

TEST(RestrictionTiles, RepeatedRestrictionIsStoredOnce) {
  const std::string ascii_map = R"(
    A----B----C----D
  )";
  const gurka::ways ways = {{"AB", {{"highway", "residential"}}},
                            {"BC", {{"highway", "residential"}}},
                            {"CD", {{"highway", "residential"}}}};
  const auto no_straight_on = restriction("no_straight_on", "AB", "BC", "CD");
  const auto map = build("repeated", ascii_map, ways, {no_straight_on, no_straight_on});
  Restrictions restrictions(map, {"AB", "BC", "CD"});

  EXPECT_EQ(restrictions.all(true), names_t({"AB BC CD"}));
  EXPECT_EQ(restrictions.all(false), names_t({"BA CB DC"}));
}

TEST(RestrictionTiles, MaxVias) {
  // The via way crosses a road at each of its inner nodes, so it has as many edges as requested
  const auto count_restrictions = [](size_t vias) {
    const std::string nodes = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz";
    const std::string via = nodes.substr(1, vias + 1);
    const std::string from = nodes.substr(0, 1) + via.front();
    const std::string to = via.back() + nodes.substr(vias + 2, 1);
    gurka::ways ways = {{from, {{"highway", "residential"}}},
                        {via, {{"highway", "residential"}}},
                        {to, {{"highway", "residential"}}}};
    const auto layout = gurka::detail::map_to_coordinates(nodes + "\n\n1", 100, {-77.2, 38.4});
    for (size_t i = 1; i + 1 < via.size(); ++i)
      ways[{via[i], '1'}] = {{"highway", "residential"}};
    const auto map =
        gurka::buildtiles(layout, ways, {}, {restriction("no_straight_on", from, via, to)},
                          "test/data/gurka_restriction_tiles_vias_" + std::to_string(vias));
    Restrictions restrictions(map, {from, to});
    const auto forward = restrictions.at(to, true);
    const auto reverse = restrictions.at({from[1], from[0]}, false);
    for (const auto& found : {forward, reverse}) {
      for (const auto& restriction : found)
        EXPECT_EQ(restriction.via_count(), vias);
    }
    return std::make_pair(forward.size(), reverse.size());
  };

  EXPECT_EQ(count_restrictions(kMaxViasPerRestriction), std::make_pair(size_t(1), size_t(1)));
  EXPECT_EQ(count_restrictions(kMaxViasPerRestriction + 1), std::make_pair(size_t(0), size_t(0)));
}

TEST(RestrictionTiles, TimeDomain) {
  const std::string ascii_map = R"(
    A----B----C----D
  )";
  const gurka::ways ways = {{"AB", {{"highway", "residential"}}},
                            {"BC", {{"highway", "residential"}}},
                            {"CD", {{"highway", "residential"}}}};
  struct expected_t {
    bool nth_weekday;
    int dow, begin_month, begin_day_dow, begin_week, begin_hrs, begin_mins, end_month, end_day_dow,
        end_week, end_hrs, end_mins;
  };
  // Weekdays: a mask from Sunday in dow, and a number from Sunday = 1 in begin_day_dow
  const std::vector<std::pair<std::string, expected_t>> cases = {
      {"Mar 5-Oct 20 Mo-Fr 07:15-18:45", {false, 62, 3, 5, 0, 7, 15, 10, 20, 0, 18, 45}},
      {"Mar Su[2]-Nov Sa[4] Mo-Fr 07:15-18:45", {true, 62, 3, 1, 2, 7, 15, 11, 7, 4, 18, 45}},
  };
  for (const auto& [condition, expected] : cases) {
    const auto map = build("time", ascii_map, ways,
                           {restriction("no_straight_on @ (" + condition + ")", "AB", "B", "BC",
                                        "restriction:conditional")});
    Restrictions restrictions(map, {"AB", "BC", "CD"});
    const auto forward = restrictions.at("BC", true);
    const auto reverse = restrictions.at("BA", false);
    ASSERT_EQ(forward.size(), 1) << condition;
    ASSERT_EQ(reverse.size(), 1) << condition;
    for (const auto& restriction : {forward[0], reverse[0]}) {
      EXPECT_TRUE(restriction.has_dt()) << condition;
      EXPECT_EQ(restriction.dt_type(), expected.nth_weekday) << condition;
      EXPECT_EQ(restriction.dow(), expected.dow) << condition;
      EXPECT_EQ(restriction.begin_month(), expected.begin_month) << condition;
      EXPECT_EQ(restriction.begin_day_dow(), expected.begin_day_dow) << condition;
      EXPECT_EQ(restriction.begin_week(), expected.begin_week) << condition;
      EXPECT_EQ(restriction.begin_hrs(), expected.begin_hrs) << condition;
      EXPECT_EQ(restriction.begin_mins(), expected.begin_mins) << condition;
      EXPECT_EQ(restriction.end_month(), expected.end_month) << condition;
      EXPECT_EQ(restriction.end_day_dow(), expected.end_day_dow) << condition;
      EXPECT_EQ(restriction.end_week(), expected.end_week) << condition;
      EXPECT_EQ(restriction.end_hrs(), expected.end_hrs) << condition;
      EXPECT_EQ(restriction.end_mins(), expected.end_mins) << condition;
    }
  }
}
