#include "map_overlay.hpp"

#include <algorithm>
#include <cmath>

namespace neon::sim {

namespace {

constexpr double kPi = 3.14159265358979323846;
constexpr int kInitialSides = 12;
constexpr double kClipEps = 1e-7;
constexpr double kMinEdgeLenM = 8.0;

// Clips convex polygon `poly` to half-plane: (p - mid) . normal <= 0.
std::vector<Vec2d> ClipPolygonHalfPlane(
    const std::vector<Vec2d>& poly,
    Vec2d mid,
    Vec2d normal) {
  if (poly.empty()) return {};
  std::vector<Vec2d> out;
  out.reserve(poly.size() + 1);

  auto eval = [&](Vec2d p) -> double {
    return (p.x - mid.x) * normal.x + (p.y - mid.y) * normal.y;
  };

  const size_t n = poly.size();
  for (size_t i = 0; i < n; ++i) {
    const Vec2d a = poly[i];
    const Vec2d b = poly[(i + 1) % n];
    const double da = eval(a);
    const double db = eval(b);
    const bool a_in = da <= kClipEps;
    const bool b_in = db <= kClipEps;

    if (a_in && b_in) {
      out.push_back(b);
    } else if (a_in && !b_in) {
      const double denom = da - db;
      if (std::fabs(denom) > 1e-12) {
        const double t = std::clamp(da / denom, 0.0, 1.0);
        out.push_back(Vec2d{a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)});
      }
    } else if (!a_in && b_in) {
      const double denom = da - db;
      if (std::fabs(denom) > 1e-12) {
        const double t = std::clamp(da / denom, 0.0, 1.0);
        out.push_back(Vec2d{a.x + t * (b.x - a.x), a.y + t * (b.y - a.y)});
      }
      out.push_back(b);
    }
  }
  return out;
}

std::vector<Vec2d> CleanPolygonVertices(const std::vector<Vec2d>& poly) {
  if (poly.size() < 3) return poly;
  std::vector<Vec2d> out;
  out.reserve(poly.size());
  for (const auto& p : poly) {
    if (out.empty()) {
      out.push_back(p);
      continue;
    }
    const double dx = p.x - out.back().x;
    const double dy = p.y - out.back().y;
    if (dx * dx + dy * dy >= kMinEdgeLenM * kMinEdgeLenM) {
      out.push_back(p);
    }
  }
  while (out.size() > 3) {
    const double dx = out.front().x - out.back().x;
    const double dy = out.front().y - out.back().y;
    if (dx * dx + dy * dy < kMinEdgeLenM * kMinEdgeLenM) {
      out.pop_back();
    } else {
      break;
    }
  }
  // If degenerate after edge cleanup, fall back to original vertices.
  if (out.size() < 3) return poly;
  return out;
}

bool ComputeNormalization(
    const std::array<Vec2d, 4>& pts,
    double& cx,
    double& cy,
    double& scale) {
  cx = 0.0;
  cy = 0.0;
  for (const auto& p : pts) {
    if (!std::isfinite(p.x) || !std::isfinite(p.y)) return false;
    cx += p.x;
    cy += p.y;
  }
  cx *= 0.25;
  cy *= 0.25;
  double mean_dist = 0.0;
  for (const auto& p : pts) {
    mean_dist += std::hypot(p.x - cx, p.y - cy);
  }
  mean_dist *= 0.25;
  if (mean_dist < 1e-6) return false;
  scale = std::sqrt(2.0) / mean_dist;
  return true;
}

std::array<double, 9> MatMul3x3(
    const std::array<double, 9>& a,
    const std::array<double, 9>& b) {
  std::array<double, 9> r{};
  for (int row = 0; row < 3; ++row) {
    for (int col = 0; col < 3; ++col) {
      r[row * 3 + col] =
          a[row * 3 + 0] * b[0 * 3 + col] +
          a[row * 3 + 1] * b[1 * 3 + col] +
          a[row * 3 + 2] * b[2 * 3 + col];
    }
  }
  return r;
}

uint32_t PackRgba(uint8_t r, uint8_t g, uint8_t b, uint8_t a) {
  return (static_cast<uint32_t>(r) << 24U) |
         (static_cast<uint32_t>(g) << 16U) |
         (static_cast<uint32_t>(b) << 8U) |
         static_cast<uint32_t>(a);
}

} // namespace

bool Homography2D::Project(double wx, double wy, double& out_sx, double& out_sy) const {
  if (!valid) return false;
  const double denom = h[6] * wx + h[7] * wy + h[8];
  if (!std::isfinite(denom) || std::fabs(denom) < 1e-9) return false;
  const double sx = (h[0] * wx + h[1] * wy + h[2]) / denom;
  const double sy = (h[3] * wx + h[4] * wy + h[5]) / denom;
  if (!std::isfinite(sx) || !std::isfinite(sy)) return false;
  out_sx = sx;
  out_sy = sy;
  return true;
}

double DefaultMapNodeRadiusCap(double wx, double wy) {
  // Night City urban core sits roughly within [-2600..900] x [-2600..2500].
  const bool is_outer_badlands = (wx > 900.0 || wy < -2700.0 || wy > 2600.0 || wx < -2700.0);
  return is_outer_badlands ? 1150.0 : 520.0;
}

std::vector<MapNodePolygon> BuildBoundedVoronoiPolygons(const std::vector<MapNodeSeed>& nodes) {
  std::vector<MapNodePolygon> result;
  result.reserve(nodes.size());

  for (size_t i = 0; i < nodes.size(); ++i) {
    const auto& ni = nodes[i];
    const double cap = ni.radius_cap_m > 10.0 ? ni.radius_cap_m : DefaultMapNodeRadiusCap(ni.x, ni.y);

    std::vector<Vec2d> poly;
    poly.reserve(kInitialSides);
    for (int k = 0; k < kInitialSides; ++k) {
      const double ang = (2.0 * kPi * static_cast<double>(k)) / static_cast<double>(kInitialSides);
      poly.push_back(Vec2d{ni.x + cap * std::cos(ang), ni.y + cap * std::sin(ang)});
    }

    for (size_t j = 0; j < nodes.size(); ++j) {
      if (i == j) continue;
      const auto& nj = nodes[j];
      const double dx = nj.x - ni.x;
      const double dy = nj.y - ni.y;
      const double dist_sq = dx * dx + dy * dy;
      if (dist_sq < 1e-4) continue;
      const double max_range = 2.0 * cap;
      if (dist_sq > max_range * max_range) continue;

      const Vec2d mid{0.5 * (ni.x + nj.x), 0.5 * (ni.y + nj.y)};
      const Vec2d normal{dx, dy};
      poly = ClipPolygonHalfPlane(poly, mid, normal);
      if (poly.size() < 3) break;
    }

    poly = CleanPolygonVertices(poly);
    // Guarantee every node produces at least a small valid octagon if co-located.
    if (poly.size() < 3) {
      poly.clear();
      const double fallback_r = 45.0;
      for (int k = 0; k < 6; ++k) {
        const double ang = (2.0 * kPi * static_cast<double>(k)) / 6.0;
        poly.push_back(Vec2d{ni.x + fallback_r * std::cos(ang), ni.y + fallback_r * std::sin(ang)});
      }
    }

    MapNodePolygon mp;
    mp.node_id = ni.node_id;
    mp.world_verts = std::move(poly);
    result.push_back(std::move(mp));
  }

  return result;
}

Homography2D SolveHomography4Pt(
    const std::array<Vec2d, 4>& world_pts,
    const std::array<Vec2d, 4>& screen_pts) {
  Homography2D out;

  double wcx = 0.0, wcy = 0.0, ws = 1.0;
  double scx = 0.0, scy = 0.0, ss = 1.0;
  if (!ComputeNormalization(world_pts, wcx, wcy, ws) ||
      !ComputeNormalization(screen_pts, scx, scy, ss)) {
    return out;
  }

  // Build 8x9 augmented matrix for normalized correspondences (h8 = 1).
  double m[8][9] = {};
  for (int i = 0; i < 4; ++i) {
    const double x = (world_pts[i].x - wcx) * ws;
    const double y = (world_pts[i].y - wcy) * ws;
    const double u = (screen_pts[i].x - scx) * ss;
    const double v = (screen_pts[i].y - scy) * ss;

    const int r0 = 2 * i;
    m[r0][0] = x;
    m[r0][1] = y;
    m[r0][2] = 1.0;
    m[r0][3] = 0.0;
    m[r0][4] = 0.0;
    m[r0][5] = 0.0;
    m[r0][6] = -u * x;
    m[r0][7] = -u * y;
    m[r0][8] = u;

    const int r1 = 2 * i + 1;
    m[r1][0] = 0.0;
    m[r1][1] = 0.0;
    m[r1][2] = 0.0;
    m[r1][3] = x;
    m[r1][4] = y;
    m[r1][5] = 1.0;
    m[r1][6] = -v * x;
    m[r1][7] = -v * y;
    m[r1][8] = v;
  }

  // Gaussian elimination with partial pivoting.
  for (int col = 0; col < 8; ++col) {
    int pivot_row = col;
    double max_val = std::fabs(m[col][col]);
    for (int row = col + 1; row < 8; ++row) {
      const double v = std::fabs(m[row][col]);
      if (v > max_val) {
        max_val = v;
        pivot_row = row;
      }
    }
    if (max_val < 1e-10) {
      return out; // Degenerate / collinear anchor configuration
    }
    if (pivot_row != col) {
      for (int k = col; k < 9; ++k) {
        std::swap(m[col][k], m[pivot_row][k]);
      }
    }
    const double pivot = m[col][col];
    for (int k = col; k < 9; ++k) {
      m[col][k] /= pivot;
    }
    for (int row = 0; row < 8; ++row) {
      if (row == col) continue;
      const double factor = m[row][col];
      if (std::fabs(factor) < 1e-15) continue;
      for (int k = col; k < 9; ++k) {
        m[row][k] -= factor * m[col][k];
      }
    }
  }

  std::array<double, 9> h_norm = {
      m[0][8], m[1][8], m[2][8],
      m[3][8], m[4][8], m[5][8],
      m[6][8], m[7][8], 1.0,
  };

  // Un-normalize: H = T_screen^-1 * H_norm * T_world
  const std::array<double, 9> t_world = {
      ws, 0.0, -ws * wcx,
      0.0, ws, -ws * wcy,
      0.0, 0.0, 1.0,
  };
  const std::array<double, 9> inv_t_screen = {
      1.0 / ss, 0.0, scx,
      0.0, 1.0 / ss, scy,
      0.0, 0.0, 1.0,
  };

  out.h = MatMul3x3(inv_t_screen, MatMul3x3(h_norm, t_world));
  if (std::fabs(out.h[8]) > 1e-12) {
    const double inv_h8 = 1.0 / out.h[8];
    for (double& v : out.h) v *= inv_h8;
  }
  out.valid = true;

  // Sanity-check anchor round-trip error (< 1.0 px).
  for (int i = 0; i < 4; ++i) {
    double px = 0.0, py = 0.0;
    if (!out.Project(world_pts[i].x, world_pts[i].y, px, py)) {
      out.valid = false;
      return out;
    }
    if (std::hypot(px - screen_pts[i].x, py - screen_pts[i].y) > 1.0) {
      out.valid = false;
      return out;
    }
  }
  return out;
}

uint32_t ComputeMapModeColorRgba(
    MapVisualMode mode,
    uint32_t faction_rgba,
    double loyalty_pct,
    bool has_active_contract,
    bool has_active_covert_op,
    bool has_active_battle,
    bool is_untitled) {
  switch (mode) {
    case MapVisualMode::Loyalty: {
      if (loyalty_pct < 25.0) return PackRgba(229, 57, 53, 255);   // Crimson (revolt risk)
      if (loyalty_pct < 50.0) return PackRgba(251, 140, 0, 255);   // Amber-orange (unrest)
      if (loyalty_pct < 75.0) return PackRgba(253, 216, 53, 255);  // Yellow (stable)
      return PackRgba(38, 198, 218, 255);                          // Cyan-teal (loyal)
    }
    case MapVisualMode::ContractsAndOps: {
      if (has_active_battle) return PackRgba(255, 82, 82, 255);    // Bright battle red
      if (has_active_contract) return PackRgba(255, 213, 79, 255); // Gold contract target
      if (has_active_covert_op) return PackRgba(224, 64, 251, 255);// Neon magenta covert op
      return PackRgba(84, 110, 122, 255);                          // Muted slate
    }
    case MapVisualMode::Territory:
    default: {
      if (has_active_battle) {
        return PackRgba(255, 64, 64, 255);
      }
      uint8_t r = static_cast<uint8_t>((faction_rgba >> 24U) & 0xFFU);
      uint8_t g = static_cast<uint8_t>((faction_rgba >> 16U) & 0xFFU);
      uint8_t b = static_cast<uint8_t>((faction_rgba >> 8U) & 0xFFU);
      if (is_untitled) {
        // Desaturate slightly toward steel gray for untitled occupations.
        r = static_cast<uint8_t>((static_cast<int>(r) * 3 + 110) / 4);
        g = static_cast<uint8_t>((static_cast<int>(g) * 3 + 110) / 4);
        b = static_cast<uint8_t>((static_cast<int>(b) * 3 + 110) / 4);
      }
      return PackRgba(r, g, b, 255);
    }
  }
}

} // namespace neon::sim
