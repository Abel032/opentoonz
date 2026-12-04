#pragma once

#ifndef TVECTORRASTERIZER_INCLUDED
#define TVECTORRASTERIZER_INCLUDED

#include "tgeometry.h"
#include "tvectorrenderdata.h"

#include <functional>
#include <memory>

#undef DVAPI
#undef DVVAR
#ifdef TOONZLIB_EXPORTS
#define DVAPI DV_EXPORT_API
#define DVVAR DV_EXPORT_VAR
#else
#define DVAPI DV_IMPORT_API
#define DVVAR DV_IMPORT_VAR
#endif

class TPalette;
class QOpenGLFramebufferObject;

class DVAPI TVectorRasterizer {
public:
  // Returns an even-sized camera-pixel rectangle, optionally padded in pixels.
  static TRectD getPixelBounds(const TRectD &worldBounds,
                              const TPointD &cameraDpi,
                              int paddingPixels = 0);
  static TDimension getRasterSize(const TRectD &pixelBounds);

  // Creates the shared production settings; callers choose the AA preference.
  static TVectorRenderData makeProductionRenderData(
      const TPointD &cameraDpi, const TPalette *palette, bool antialiasing,
      bool show0ThickStrokes);

  // Returns a grow-only framebuffer owned by the current OpenGL context.
  static QOpenGLFramebufferObject *getFramebuffer(
      const TDimension &requiredSize,
      std::unique_ptr<QOpenGLFramebufferObject> &temporaryFramebuffer);

  // The target framebuffer must be bound; GL and matrix state are restored.
  static void renderToCurrentFramebuffer(
      const TRectD &pixelBounds, const TDimension &renderSize,
      const std::function<void()> &draw);
};

#endif  // TVECTORRASTERIZER_INCLUDED
