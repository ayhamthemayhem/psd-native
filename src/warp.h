// Smart object warp rendering. Photoshop places smart object content through a warp: a surface
// that maps the content's UV square (0..1) onto the canvas. The caller evaluates that surface on a
// vertex grid (PhotoshopAPI's SmartObject::Warp::surface()); this renders the content through it.
// Pure C++: no PhotoshopAPI, no Node.
#pragma once

#include <cstdint>
#include <vector>

#include "composite.h"
#include "fit.h"

namespace psdnative {

// The warp surface evaluated on an nx x ny vertex grid (nx, ny >= 2), row-major. Vertex (i, j)
// sits at canvas position (xy[2k], xy[2k + 1]), k = j * nx + i, and carries
// UV (i / (nx - 1), j / (ny - 1)). Each grid cell is drawn as two triangles.
struct WarpMesh {
  uint32_t nx = 0;
  uint32_t ny = 0;
  std::vector<double> xy;
};

// Render `content` (straight RGBA: the smart object's whole content at its original size) through
// `mesh`. The result is straight RGBA on the canvas grid, clipped to [0, canvas_w) x [0, canvas_h);
// empty when the mesh is off canvas.
//
// Each pixel takes 4 x 4 samples. A sample inside the mesh reads the content bilinearly, in
// premultiplied space; samples outside count as transparent, which antialiases the edges.
// `linear`: convert the content's colour from sRGB to linear light first (32-bit documents).
// Throws std::bad_alloc; other inputs are handled (a non-finite vertex gives an empty result).
LayerPixels render_warp(const ImageF& content, const WarpMesh& mesh, uint32_t canvas_w, uint32_t canvas_h,
                        bool linear);

}  // namespace psdnative
