/* Glass9x app-local Win32 i486 OpenGL 1.1-style fixed-function frontend.
 *
 * App-local library (G9XGL.DLL), NOT a system OPENGL32.DLL replacement.
 * Dynamically backed by G9XGPU.DLL (../g9xgpu.h).
 *
 * Clients may include standard <windows.h> and <GL/gl.h> (plus this header
 * for G9XGL-specific WGL/offscreen helpers) and link against libg9xgl.a.
 */
#ifndef GLASS9X_GL_H
#define GLASS9X_GL_H

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <GL/gl.h>

#ifndef GL_BGR_EXT
#define GL_BGR_EXT  0x80E0
#endif
#ifndef GL_BGRA_EXT
#define GL_BGRA_EXT 0x80E1
#endif

#ifdef __cplusplus
extern "C" {
#endif

/* Standard Win32 WGL pixel-format and buffer presentation exports provided
 * directly by app-local G9XGL.DLL (so clients need not route through system
 * GDI32/OPENGL32 ICD plumbing). */
int  WINAPI wglChoosePixelFormat(HDC hdc, CONST PIXELFORMATDESCRIPTOR *ppfd);
int  WINAPI wglDescribePixelFormat(HDC hdc, int iPixelFormat, UINT nBytes,
                                   LPPIXELFORMATDESCRIPTOR ppfd);
int  WINAPI wglGetPixelFormat(HDC hdc);
BOOL WINAPI wglSetPixelFormat(HDC hdc, int iPixelFormat,
                              CONST PIXELFORMATDESCRIPTOR *ppfd);
BOOL WINAPI wglSwapBuffers(HDC hdc);

/* Optional Glass9x app-local helpers for explicit-size offscreen contexts
 * and direct AuroraCSM host overlay presentation (g9_present(NULL, 0, 0)). */
HGLRC WINAPI g9glCreateOffscreenContext(unsigned width, unsigned height);
BOOL  WINAPI g9glPresentOverlay(void);

#ifdef __cplusplus
}
#endif

#endif /* GLASS9X_GL_H */
