#pragma once

#include <array>
#include <cstdint>
#include <vector>

namespace neon::sim {

// Pure C++20 World Map geometry, 4-anchor projective homography, and map-mode
// coloring for the 123-node strategic map overlay. Zero OS, SQLite, or engine deps.

struct Vec2d {
  double x = 0.0;
  double y = 0.0;
};

struct MapNodeSeed {
  int32_t node_id = 0;
  double x = 0.0;
  double y = 0.0;
  double radius_cap_m = 600.0;
};

struct MapNodePolygon {
  int32_t node_id = 0;
  std::vector<Vec2d> world_verts; // CCW convex polygon in world XY metres
};

enum class MapVisualMode : int32_t {
  Territory = 0,
  Loyalty = 1,
  ContractsAndOps = 2,
};

// 3x3 projective homography mapping world ground-plane (wx, wy) -> ink screen (sx, sy).
struct Homography2D {
  std::array<double, 9> h = {1.0, 0.0, 0.0, 0.0, 1.0, 0.0, 0.0, 0.0, 1.0};
  bool valid = false;

  [[nodiscard]] bool Project(double wx, double wy, double& out_sx, double& out_sy) const;
};

// Deterministic bounded Voronoi partition: starts from a 12-gon of radius_cap_m
// around each node and clips against every neighbor's perpendicular bisector.
// Guarantees strictly convex, non-overlapping polygons with shared edges.
[[nodiscard]] std::vector<MapNodePolygon> BuildBoundedVoronoiPolygons(
    const std::vector<MapNodeSeed>& nodes);

// Default radius cap: tighter in dense Night City core, wider in outer Badlands.
[[nodiscard]] double DefaultMapNodeRadiusCap(double wx, double wy);

// Solves the exact 3x3 projective homography from 4 non-collinear world->screen pairs
// using Hartley normalization and Gaussian elimination with partial pivoting.
[[nodiscard]] Homography2D SolveHomography4Pt(
    const std::array<Vec2d, 4>& world_pts,
    const std::array<Vec2d, 4>& screen_pts);

// Returns packed 0xRRGGBBAA color for a node under the selected strategic map mode.
[[nodiscard]] uint32_t ComputeMapModeColorRgba(
    MapVisualMode mode,
    uint32_t faction_rgba,
    double loyalty_pct,
    bool has_active_contract,
    bool has_active_covert_op,
    bool has_active_battle,
    bool is_untitled);

} // namespace neon::sim
