#include <cmath>
#include <iostream>
#include <string>
#include <vector>

#include "map_overlay.hpp"
#include "store.hpp"

namespace {

int g_map_failures = 0;

#define NC_MAP_CHECK(expr)                                                            \
  do {                                                                                \
    if (!(expr)) {                                                                    \
      std::cerr << "[FAIL] " << __FILE__ << ":" << __LINE__ << ": " #expr << "\n";    \
      ++g_map_failures;                                                               \
      return;                                                                         \
    }                                                                                 \
  } while (0)

double Cross2(neon::sim::Vec2d o, neon::sim::Vec2d a, neon::sim::Vec2d b) {
  return (a.x - o.x) * (b.y - o.y) - (a.y - o.y) * (b.x - o.x);
}

void TestHomographyExactPerspective() {
  using namespace neon::sim;
  // Simulate a tilted + rotated perspective camera projecting Night City ground plane.
  const std::array<double, 9> gt = {
      0.24, 0.03, 960.0,
      -0.02, -0.22, 540.0,
      0.000015, -0.000025, 1.0,
  };
  auto apply_gt = [&](Vec2d w) -> Vec2d {
    const double d = gt[6] * w.x + gt[7] * w.y + gt[8];
    return Vec2d{(gt[0] * w.x + gt[1] * w.y + gt[2]) / d,
                 (gt[3] * w.x + gt[4] * w.y + gt[5]) / d};
  };

  const std::array<Vec2d, 4> world_anchors = {{
      {-2400.0, -2400.0},
      {2400.0, -2400.0},
      {2400.0, 2400.0},
      {-2400.0, 2400.0},
  }};
  std::array<Vec2d, 4> screen_anchors{};
  for (int i = 0; i < 4; ++i) {
    screen_anchors[i] = apply_gt(world_anchors[i]);
  }

  const auto H = SolveHomography4Pt(world_anchors, screen_anchors);
  NC_MAP_CHECK(H.valid);

  // Verify sub-0.01 px projection accuracy on arbitrary interior & exterior points.
  const std::vector<Vec2d> probes = {
      {0.0, 0.0},
      {-1383.6, 1271.2}, // H10
      {4984.9, -687.6},  // Badlands
      {-1554.3, 623.0},  // Corpo Plaza
  };
  for (const auto& w : probes) {
    const Vec2d expected = apply_gt(w);
    double sx = 0.0, sy = 0.0;
    NC_MAP_CHECK(H.Project(w.x, w.y, sx, sy));
    NC_MAP_CHECK(std::hypot(sx - expected.x, sy - expected.y) < 1e-3);
  }

  // Collinear anchors must be rejected cleanly.
  const std::array<Vec2d, 4> bad_screen = {{{0, 0}, {100, 0}, {200, 0}, {300, 0}}};
  const auto H_bad = SolveHomography4Pt(world_anchors, bad_screen);
  NC_MAP_CHECK(!H_bad.valid);
}

void TestBoundedVoronoiOverWorldDb(const std::string& world_db_path) {
  using namespace neon::sim;
  neon::store::WorldDb db;
  std::string err;
  NC_MAP_CHECK(db.Open(world_db_path, true, err));

  const auto& gnodes = db.GarrisonNodes();
  NC_MAP_CHECK(gnodes.size() == 123U);

  std::vector<MapNodeSeed> seeds;
  seeds.reserve(gnodes.size());
  for (const auto& g : gnodes) {
    seeds.push_back(MapNodeSeed{
        g.node_id,
        g.area_pos.x,
        g.area_pos.y,
        DefaultMapNodeRadiusCap(g.area_pos.x, g.area_pos.y),
    });
  }

  const auto polys = BuildBoundedVoronoiPolygons(seeds);
  NC_MAP_CHECK(polys.size() == 123U);

  for (size_t i = 0; i < polys.size(); ++i) {
    const auto& p = polys[i];
    NC_MAP_CHECK(p.node_id == seeds[i].node_id);
    NC_MAP_CHECK(p.world_verts.size() >= 3U);
    NC_MAP_CHECK(p.world_verts.size() <= 24U);

    // Every polygon must be strictly CCW convex and contain its own seed center.
    const size_t n = p.world_verts.size();
    const Vec2d center{seeds[i].x, seeds[i].y};
    for (size_t k = 0; k < n; ++k) {
      const Vec2d a = p.world_verts[k];
      const Vec2d b = p.world_verts[(k + 1) % n];
      const Vec2d c = p.world_verts[(k + 2) % n];
      NC_MAP_CHECK(Cross2(a, b, c) >= -1e-3);
      NC_MAP_CHECK(Cross2(a, b, center) >= -1e-3);
    }
  }
}

void TestMapModeColors() {
  using namespace neon::sim;
  const uint32_t loyal = ComputeMapModeColorRgba(MapVisualMode::Loyalty, 0xFF0000FFu, 82.0, false, false, false, false);
  const uint32_t revolt = ComputeMapModeColorRgba(MapVisualMode::Loyalty, 0x00FF00FFu, 15.0, false, false, false, false);
  NC_MAP_CHECK(loyal != revolt);

  const uint32_t contract_col = ComputeMapModeColorRgba(MapVisualMode::ContractsAndOps, 0xFFFFFFFFu, 80.0, true, false, false, false);
  const uint32_t idle_col = ComputeMapModeColorRgba(MapVisualMode::ContractsAndOps, 0xFFFFFFFFu, 80.0, false, false, false, false);
  NC_MAP_CHECK(contract_col != idle_col);
}

} // namespace

int RunMapOverlayTests(const std::string& world_db_path) {
  g_map_failures = 0;
  TestHomographyExactPerspective();
  TestBoundedVoronoiOverWorldDb(world_db_path);
  TestMapModeColors();
  return g_map_failures;
}
