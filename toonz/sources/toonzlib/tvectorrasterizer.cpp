#include "toonz/tvectorrasterizer.h"

#include "toonz/stage.h"
#include "tgl.h"

#include <QOpenGLContext>
#include <QOpenGLFramebufferObject>
#include <QSurface>

#include <algorithm>
#include <cassert>
#include <cmath>
#include <memory>

namespace {

constexpr size_t kMaxCachedFramebufferPixels = 8u * 1024u * 1024u;

class OpenGLStateGuard {
  GLint m_matrixMode;

public:
  OpenGLStateGuard() {
    glGetIntegerv(GL_MATRIX_MODE, &m_matrixMode);
    glPushAttrib(GL_ALL_ATTRIB_BITS);

    glMatrixMode(GL_MODELVIEW);
    glPushMatrix();
    glMatrixMode(GL_PROJECTION);
    glPushMatrix();
  }

  ~OpenGLStateGuard() {
    glMatrixMode(GL_PROJECTION);
    glPopMatrix();
    glMatrixMode(GL_MODELVIEW);
    glPopMatrix();
    glPopAttrib();
    glMatrixMode(m_matrixMode);
  }
};

class ContextFramebufferCache final : public QObject {
  QOpenGLContext *m_context;
  std::unique_ptr<QOpenGLFramebufferObject> m_framebuffer;

public:
  explicit ContextFramebufferCache(QOpenGLContext *context)
      : QObject(context), m_context(context) {
    QObject::connect(context, &QOpenGLContext::aboutToBeDestroyed, this,
                     [this]() { cleanup(); });
  }

  ~ContextFramebufferCache() override { cleanup(); }

  QOpenGLFramebufferObject *get(
      const TDimension &requiredSize,
      std::unique_ptr<QOpenGLFramebufferObject> &temporaryFramebuffer) {
    if (requiredSize.lx <= 0 || requiredSize.ly <= 0) return nullptr;

    GLint maxTextureSize = 0;
    glGetIntegerv(GL_MAX_TEXTURE_SIZE, &maxTextureSize);
    if (requiredSize.lx > maxTextureSize ||
        requiredSize.ly > maxTextureSize) {
      qWarning("Vector rasterization exceeds the framebuffer texture limit.");
      return nullptr;
    }

    const size_t requiredPixels =
        static_cast<size_t>(requiredSize.lx) * requiredSize.ly;
    if (requiredPixels > kMaxCachedFramebufferPixels) {
      temporaryFramebuffer.reset(
          new QOpenGLFramebufferObject(requiredSize.lx, requiredSize.ly));
      if (!temporaryFramebuffer->isValid()) {
        qWarning("Unable to create vector rasterization framebuffer.");
        temporaryFramebuffer.reset();
        return nullptr;
      }
      return temporaryFramebuffer.get();
    }

    if (m_framebuffer && m_framebuffer->width() >= requiredSize.lx &&
        m_framebuffer->height() >= requiredSize.ly)
      return m_framebuffer.get();

    const int currentWidth  = m_framebuffer ? m_framebuffer->width() : 0;
    const int currentHeight = m_framebuffer ? m_framebuffer->height() : 0;
    const auto grow = [maxTextureSize](int current, int requested) {
      if (current >= requested) return current;
      const int growth = std::max(512, current / 4);
      return std::min(maxTextureSize, std::max(requested, current + growth));
    };
    int width  = grow(currentWidth, requiredSize.lx);
    int height = grow(currentHeight, requiredSize.ly);
    if (static_cast<size_t>(width) * height > kMaxCachedFramebufferPixels) {
      width  = requiredSize.lx;
      height = requiredSize.ly;
    }

    std::unique_ptr<QOpenGLFramebufferObject> framebuffer(
        new QOpenGLFramebufferObject(width, height));
    if (!framebuffer->isValid()) {
      qWarning("Unable to create vector rasterization framebuffer.");
      return nullptr;
    }

    m_framebuffer.swap(framebuffer);
    return m_framebuffer.get();
  }

private:
  void cleanup() {
    if (!m_framebuffer) return;

    QOpenGLContext *previousContext = QOpenGLContext::currentContext();
    bool switchedContext = false;
    if (previousContext != m_context) {
      QSurface *surface = m_context->surface();
      if (!surface || !m_context->makeCurrent(surface)) {
        qWarning("Unable to make vector rasterization context current for "
                 "framebuffer cleanup.");
        m_framebuffer.release();
        return;
      }
      switchedContext = true;
    }

    m_framebuffer.reset();

    if (switchedContext) {
      m_context->doneCurrent();
      if (previousContext && previousContext->surface())
        previousContext->makeCurrent(previousContext->surface());
    }
  }
};

ContextFramebufferCache *framebufferCacheForCurrentContext() {
  QOpenGLContext *context = QOpenGLContext::currentContext();
  if (!context) {
    qWarning("Vector rasterization requires a current OpenGL context.");
    return nullptr;
  }

  const QObjectList children = context->children();
  for (QObject *child : children) {
    ContextFramebufferCache *cache =
        dynamic_cast<ContextFramebufferCache *>(child);
    if (cache) return cache;
  }
  return new ContextFramebufferCache(context);
}

}  // namespace

TRectD TVectorRasterizer::getPixelBounds(const TRectD &worldBounds,
                                         const TPointD &cameraDpi,
                                         int paddingPixels) {
  if (worldBounds.isEmpty() || cameraDpi.x <= 0.0 || cameraDpi.y <= 0.0 ||
      paddingPixels < 0)
    return TRectD();

  const double sx = cameraDpi.x / Stage::inch;
  const double sy = cameraDpi.y / Stage::inch;

  double x0 = std::floor(worldBounds.x0 * sx) - paddingPixels;
  double y0 = std::floor(worldBounds.y0 * sy) - paddingPixels;
  double x1 = std::ceil(worldBounds.x1 * sx) + paddingPixels;
  double y1 = std::ceil(worldBounds.y1 * sy) + paddingPixels;

  if (static_cast<int>(x1 - x0) % 2) ++x1;
  if (static_cast<int>(y1 - y0) % 2) ++y1;

  return TRectD(x0, y0, x1, y1);
}

TDimension TVectorRasterizer::getRasterSize(const TRectD &pixelBounds) {
  if (pixelBounds.isEmpty()) return TDimension();
  return TDimension(static_cast<int>(pixelBounds.getLx()),
                    static_cast<int>(pixelBounds.getLy()));
}

TVectorRenderData TVectorRasterizer::makeProductionRenderData(
    const TPointD &cameraDpi, const TPalette *palette, bool antialiasing,
    bool show0ThickStrokes) {
  const double sx = cameraDpi.x / Stage::inch;
  const double sy = cameraDpi.y / Stage::inch;
  TVectorRenderData renderData(TVectorRenderData::ProductionSettings(),
                               TScale(sx, sy), TRect(), palette);
  renderData.m_antiAliasing     = antialiasing;
  renderData.m_show0ThickStrokes = show0ThickStrokes;
  return renderData;
}

QOpenGLFramebufferObject *TVectorRasterizer::getFramebuffer(
    const TDimension &requiredSize,
    std::unique_ptr<QOpenGLFramebufferObject> &temporaryFramebuffer) {
  ContextFramebufferCache *cache = framebufferCacheForCurrentContext();
  return cache ? cache->get(requiredSize, temporaryFramebuffer) : nullptr;
}

void TVectorRasterizer::renderToCurrentFramebuffer(
    const TRectD &pixelBounds, const TDimension &renderSize,
    const std::function<void()> &draw) {
  assert(!pixelBounds.isEmpty());
  assert(renderSize.lx > 0 && renderSize.ly > 0);
  assert(draw);
  if (pixelBounds.isEmpty() || renderSize.lx <= 0 || renderSize.ly <= 0 ||
      !draw)
    return;

  OpenGLStateGuard stateGuard;

  glDisable(GL_SCISSOR_TEST);
  glColorMask(GL_TRUE, GL_TRUE, GL_TRUE, GL_TRUE);
  glViewport(0, 0, renderSize.lx, renderSize.ly);
  glClearColor(0, 0, 0, 0);
  glClear(GL_COLOR_BUFFER_BIT);

  glMatrixMode(GL_PROJECTION);
  glLoadIdentity();
  gluOrtho2D(pixelBounds.x0, pixelBounds.x1, pixelBounds.y0, pixelBounds.y1);
  glMatrixMode(GL_MODELVIEW);
  glLoadIdentity();

  draw();
}
