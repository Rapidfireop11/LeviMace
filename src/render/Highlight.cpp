#include "render/Highlight.hpp"

#include "common/Log.hpp"
#include "game/Memory.hpp"
#include "game/Offsets.hpp"

#include <array>
#include <cmath>
#include <cstring>
#include <mutex>

namespace levimace {
namespace {

// The 12 edges of a box, as index pairs into the 8 corners.
constexpr int kEdges[Highlight::kEdgeCount][2] = {
    {0, 1}, {1, 2}, {2, 3}, {3, 0}, // bottom ring
    {4, 5}, {5, 6}, {6, 7}, {7, 4}, // top ring
    {0, 4}, {1, 5}, {2, 6}, {3, 7}, // verticals
};

// Corner order: bottom ring CCW from min/min/min, then the same ring at maxY.
using Corners = std::array<std::array<float, 3>, 8>;

Corners cornersOf(const HighlightBox &box) {
  return {{
      {box.min.x, box.min.y, box.min.z},
      {box.max.x, box.min.y, box.min.z},
      {box.max.x, box.min.y, box.max.z},
      {box.min.x, box.min.y, box.max.z},
      {box.min.x, box.max.y, box.min.z},
      {box.max.x, box.max.y, box.min.z},
      {box.max.x, box.max.y, box.max.z},
      {box.min.x, box.max.y, box.max.z},
  }};
}

std::mutex gHighlightMutex;

} // namespace

Highlight &Highlight::instance() {
  static Highlight highlight;
  return highlight;
}

void Highlight::setEnabled(bool enabled) { mEnabled = enabled; }

void Highlight::setStyle(const HighlightStyle &style) { mStyle = style; }

void Highlight::clear() {
  std::lock_guard<std::mutex> lock(gHighlightMutex);
  mBoxes.clear();
}

void Highlight::publish(std::vector<HighlightBox> boxes) {
  std::lock_guard<std::mutex> lock(gHighlightMutex);
  mBoxes = std::move(boxes);
}

void Highlight::bindFunctions(TessBeginFn begin, TessColorFn color,
                              TessVertexFn vertex, RenderMeshFn renderMesh,
                              const MaterialPtr &lineMaterial) {
  mTessBegin = begin;
  mTessColor = color;
  mTessVertex = vertex;
  mRenderMesh = renderMesh;
  mLineMaterial = lineMaterial;
  mAvailable = begin && color && vertex && renderMesh &&
               static_cast<bool>(lineMaterial);
  if (!mAvailable) {
    Log::w("[esp] world-space drawing unavailable (missing anchor or material); "
           "the highlight stays off and the RenderLevel hook is not installed");
    return;
  }
  Log::i("[esp] world-space drawing ready (selection_box material resolved)");
}

void Highlight::emitBoxEdges(const HighlightBox &box, LineSink sink, void *user) {
  if (!sink)
    return;
  const auto corners = cornersOf(box);
  for (const auto &edge : kEdges) {
    const auto &from = corners[static_cast<std::size_t>(edge[0])];
    const auto &to = corners[static_cast<std::size_t>(edge[1])];
    sink(user, from.data(), to.data(), box.color);
  }
}

void Highlight::onRenderLevel(void *levelRenderer, void *screenContext) {
  if (!mEnabled || !mAvailable)
    return;
  if (!mem::plausibleObject(levelRenderer) || !mem::plausibleObject(screenContext))
    return;

  // Snapshot: the world thread republishes this every tick.
  std::vector<HighlightBox> boxes;
  {
    std::lock_guard<std::mutex> lock(gHighlightMutex);
    if (mBoxes.empty())
      return;
    if (mBoxes.size() > 6 * 64) // 64 boxes -> 1536 vertices; plenty, and bounded
      return;
    boxes = mBoxes;
  }

  // The tessellator belongs to the world render pass; the screen context is
  // where the engine stashes it.
  auto *tessellator = const_cast<void *>(
      mem::readPtr(screenContext, offsets::kScreenContextTessellator));
  if (!mem::plausibleObject(tessellator))
    return;

  // Camera position: vertices are emitted relative to it.
  const auto *player = mem::readPtr(levelRenderer, offsets::kLevelRendererPlayer);
  if (!mem::plausibleObject(player))
    return;
  std::array<float, 3> camera{};
  const auto *cameraSrc =
      static_cast<const char *>(player) + offsets::kCameraPosition;
  if (!mem::readable(cameraSrc, sizeof(camera)))
    return;
  std::memcpy(camera.data(), cameraSrc, sizeof(camera));
  for (float value : camera) {
    if (!std::isfinite(value))
      return; // dimension switch mid-frame, or garbage: draw nothing
  }

  // ── save/restore the shader colour around our draw ───────────────────────
  // The engine keeps a 16-byte colour holder plus a dirty flag at +0x10;
  // leaving it dirty would tint the rest of the frame.
  std::array<char, 20> savedColor{};
  auto *holder = const_cast<char *>(static_cast<const char *>(
      mem::readPtr(screenContext, offsets::kScreenContextColorHolder)));
  const bool haveColorHolder = holder && mem::readable(holder, 20);
  if (haveColorHolder) {
    std::memcpy(savedColor.data(), holder, 16);
    const std::array<float, 4> white{1.0f, 1.0f, 1.0f, 1.0f};
    std::memcpy(holder, white.data(), sizeof(white));
    holder[offsets::kShaderColorDirty] = 1;
  }

  const auto vertexCount = static_cast<int>(boxes.size() * kVerticesPerBox);
  mTessBegin(tessellator, nullptr, offsets::kPrimitiveLines, vertexCount, 0);

  // Colour is set per run of equal colour rather than per vertex.
  std::uint32_t current = 0;
  bool haveColor = false;
  for (const auto &box : boxes) {
    if (!haveColor || box.color != current) {
      const float a = static_cast<float>((box.color >> 24) & 0xFF) / 255.0f;
      const float r = static_cast<float>((box.color >> 16) & 0xFF) / 255.0f;
      const float g = static_cast<float>((box.color >> 8) & 0xFF) / 255.0f;
      const float b = static_cast<float>(box.color & 0xFF) / 255.0f;
      mTessColor(tessellator, r, g, b, a);
      current = box.color;
      haveColor = true;
    }

    const auto corners = cornersOf(box);
    for (const auto &edge : kEdges) {
      for (int endpoint = 0; endpoint < 2; ++endpoint) {
        const auto &p = corners[static_cast<std::size_t>(edge[endpoint])];
        mTessVertex(tessellator, p[0] - camera[0], p[1] - camera[1],
                    p[2] - camera[2]);
      }
    }
  }

  char meshData[offsets::kOverlayMeshDataSize]{};
  // The material argument is a `const MaterialPtr&`: pass the address of the
  // 16-byte shared_ptr image, not the inner pointer.
  mRenderMesh(screenContext, tessellator, &mLineMaterial, meshData);

  if (haveColorHolder) {
    std::memcpy(holder, savedColor.data(), 16);
    holder[offsets::kShaderColorDirty] = 1;
  }
}

} // namespace levimace
