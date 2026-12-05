#pragma once

// ─────────────────────────────────────────────────────────────────────────────
// Highlight.hpp — player highlight (ESP), drawn *in world space*.
//
// This is the piece the Java original got from Fabric's WorldRenderEvents: a
// box around every nearby player, correctly occluded, correctly projected, and
// anchored to the world rather than to the screen.
//
// How it works on Bedrock:
//
//   1. we hook LevelRenderer::renderLevel, the per-frame world render pass;
//   2. we pull the engine's own Tessellator out of the ScreenContext argument,
//      so geometry goes through the same pipeline as the level itself;
//   3. we emit line vertices for each box corner, in world space minus the
//      camera position (the tessellator works camera-relative);
//   4. MeshHelpers::renderMeshImmediately draws the batch with the engine's
//      "selection_box" material, the same one vanilla uses for block outlines.
//
// Consequences of doing it this way, all of them good:
//   * the boxes sit behind terrain exactly like a vanilla block outline does,
//     because they go through the depth-tested world pass;
//   * there is no projection maths of our own to get wrong;
//   * no state leaks: the shader colour is saved/restored around the draw.
//
// Everything is optional. If any anchor or the material fails to resolve, the
// renderer reports `available() == false` and simply does not draw - it never
// guesses and never touches an unverified pointer.
// ─────────────────────────────────────────────────────────────────────────────

#include <cstdint>
#include <vector>

#include "game/Types.hpp"

namespace levimace {

struct HighlightStyle {
  // ARGB.  The two "roles" mirror the Java mod: the current target is drawn in
  // a loud colour, everyone else in a muted one.
  std::uint32_t targetColor{0xFF3FB950};
  std::uint32_t otherColor{0xFF5C6B7C};
  bool showNametags{true};
  bool showOffscreenArrow{true};
  float range{48.0f};
};

// One box to draw.  Filled by the bot every tick from verified AABBs.
struct HighlightBox {
  Vec3 min{};
  Vec3 max{};
  std::uint32_t color{};
  bool target{};
};

class Highlight {
public:
  static Highlight &instance();

  // ── engine wiring (called from Game.cpp's hook bodies) ──────────────────
  // Returns false when the drawing anchors are unavailable; the caller then
  // leaves the RenderLevel hook uninstalled.
  bool bindAnchors();
  [[nodiscard]] bool available() const { return mAvailable; }

  // Called from the RenderLevel detour, on the game thread, once per frame.
  // `levelRenderer` is the hook's `this`, `screenContext` its second argument.
  void onRenderLevel(void *levelRenderer, void *screenContext);

  // ── state ───────────────────────────────────────────────────────────────
  void publish(std::vector<HighlightBox> boxes);
  void clear();
  void setStyle(const HighlightStyle &style);
  [[nodiscard]] const HighlightStyle &style() const { return mStyle; }
  [[nodiscard]] bool enabled() const { return mEnabled; }
  void setEnabled(bool enabled);

  // Box corner/edge geometry, exposed so the self-test can verify the vertex
  // order and count without an engine.
  static constexpr int kEdgeCount = 12;
  static constexpr int kVerticesPerBox = kEdgeCount * 2;
  using LineSink = void (*)(void *user, const float *from3, const float *to3,
                            std::uint32_t argb);
  static void emitBoxEdges(const HighlightBox &box, LineSink sink, void *user);

private:
  Highlight() = default;

  // Emits one line vertex, camera-relative.
  using VertexFn = void (*)(void *tessellator, float x, float y, float z);

  HighlightStyle mStyle;
  std::vector<HighlightBox> mBoxes;
  bool mEnabled{true};
  bool mAvailable{false};

public:
  // Resolved engine functions (valid only when mAvailable).  Public so Game.cpp
  // can hand them over after resolving the anchors.
  using TessBeginFn = void (*)(void *tessellator, void *debugCallback,
                               int primitiveMode, int vertexCount, int noIndices);
  using TessColorFn = void (*)(void *tessellator, float r, float g, float b, float a);
  using TessVertexFn = void (*)(void *tessellator, float x, float y, float z);
  using RenderMeshFn = void (*)(void *screenContext, void *tessellator,
                                void *material, char *scratch);

  // A `MaterialPtr` is a 16-byte shared_ptr image.  It is deliberately NOT
  // owned: the engine's material registry owns the material, and releasing this
  // copy would drop a refcount we never took.  So the destructor does nothing
  // and the field is a plain 2-pointer struct - the same approach the verified
  // reference mods use, and the reason renderMeshImmediately() receives *its
  // address* rather than a bare object pointer.
  struct MaterialPtr {
    void *data[2]{nullptr, nullptr};
    explicit operator bool() const { return data[0] != nullptr; }
  };

  // `getMaterial` returns a shared_ptr *by value*, i.e. two registers; it must
  // be received as this struct or the second half is lost.
  using GetMaterialFn = MaterialPtr (*)(void *group, const void *hashedString);

  void bindFunctions(TessBeginFn begin, TessColorFn color, TessVertexFn vertex,
                     RenderMeshFn renderMesh, const MaterialPtr &lineMaterial);

private:
  TessBeginFn mTessBegin = nullptr;
  TessColorFn mTessColor = nullptr;
  TessVertexFn mTessVertex = nullptr;
  RenderMeshFn mRenderMesh = nullptr;
  MaterialPtr mLineMaterial;
};

} // namespace levimace
