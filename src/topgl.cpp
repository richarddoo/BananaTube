#include "topgl.h"
#include "common.h"
#include <SDL.h>
#include <cstdio>
#include <cstring>

namespace {

typedef unsigned int GLenum;
typedef unsigned char GLboolean;
typedef unsigned int GLuint;
typedef int GLint;
typedef int GLsizei;
typedef float GLfloat;
typedef char GLchar;

#define GL_TRIANGLE_STRIP 0x0005
#define GL_COLOR_BUFFER_BIT 0x00004000
#define GL_TEXTURE_2D 0x0DE1
#define GL_RGBA 0x1908
#define GL_UNSIGNED_BYTE 0x1401
#define GL_FLOAT 0x1406
#define GL_BLEND 0x0BE2
#define GL_SRC_ALPHA 0x0302
#define GL_ONE_MINUS_SRC_ALPHA 0x0303
#define GL_ARRAY_BUFFER 0x8892
#define GL_STATIC_DRAW 0x88E4
#define GL_FRAGMENT_SHADER 0x8B30
#define GL_VERTEX_SHADER 0x8B31
#define GL_COMPILE_STATUS 0x8B81
#define GL_LINK_STATUS 0x8B82
#define GL_TEXTURE0 0x84C0
#define GL_TEXTURE_MAG_FILTER 0x2800
#define GL_TEXTURE_MIN_FILTER 0x2801
#define GL_TEXTURE_WRAP_S 0x2802
#define GL_TEXTURE_WRAP_T 0x2803
#define GL_LINEAR 0x2601
#define GL_CLAMP_TO_EDGE 0x812F
#define GL_UNPACK_ALIGNMENT 0x0CF5

typedef GLuint (*PFN_CreateShader)(GLenum);
typedef void (*PFN_ShaderSource)(GLuint, GLsizei, const GLchar* const*, const GLint*);
typedef void (*PFN_CompileShader)(GLuint);
typedef void (*PFN_GetShaderiv)(GLuint, GLenum, GLint*);
typedef GLuint (*PFN_CreateProgram)(void);
typedef void (*PFN_AttachShader)(GLuint, GLuint);
typedef void (*PFN_LinkProgram)(GLuint);
typedef void (*PFN_GetProgramiv)(GLuint, GLenum, GLint*);
typedef void (*PFN_UseProgram)(GLuint);
typedef GLint (*PFN_GetAttribLocation)(GLuint, const GLchar*);
typedef GLint (*PFN_GetUniformLocation)(GLuint, const GLchar*);
typedef void (*PFN_EnableVertexAttribArray)(GLuint);
typedef void (*PFN_VertexAttribPointer)(GLuint, GLint, GLenum, GLboolean, GLsizei, const void*);
typedef void (*PFN_GenBuffers)(GLsizei, GLuint*);
typedef void (*PFN_BindBuffer)(GLenum, GLuint);
typedef void (*PFN_BufferData)(GLenum, long, const void*, GLenum);
typedef void (*PFN_ActiveTexture)(GLenum);
typedef void (*PFN_BindTexture)(GLenum, GLuint);
typedef void (*PFN_TexImage2D)(GLenum, GLint, GLint, GLsizei, GLsizei, GLint, GLenum, GLenum, const void*);
typedef void (*PFN_TexParameteri)(GLenum, GLenum, GLint);
typedef void (*PFN_Uniform1i)(GLint, GLint);
typedef void (*PFN_Viewport)(GLint, GLint, GLsizei, GLsizei);
typedef void (*PFN_ClearColor)(GLfloat, GLfloat, GLfloat, GLfloat);
typedef void (*PFN_Clear)(GLenum);
typedef void (*PFN_DrawArrays)(GLenum, GLint, GLsizei);
typedef void (*PFN_DeleteTextures)(GLsizei, const GLuint*);
typedef void (*PFN_DeleteProgram)(GLuint);
typedef void (*PFN_PixelStorei)(GLenum, GLint);
typedef void (*PFN_GenTextures)(GLsizei, GLuint*);
typedef void (*PFN_Enable)(GLenum);
typedef void (*PFN_Disable)(GLenum);
typedef void (*PFN_BlendFunc)(GLenum, GLenum);

#define GLFN(name, type) static type p_##name = nullptr
GLFN(CreateShader, PFN_CreateShader);
GLFN(ShaderSource, PFN_ShaderSource);
GLFN(CompileShader, PFN_CompileShader);
GLFN(GetShaderiv, PFN_GetShaderiv);
GLFN(CreateProgram, PFN_CreateProgram);
GLFN(AttachShader, PFN_AttachShader);
GLFN(LinkProgram, PFN_LinkProgram);
GLFN(GetProgramiv, PFN_GetProgramiv);
GLFN(UseProgram, PFN_UseProgram);
GLFN(GetAttribLocation, PFN_GetAttribLocation);
GLFN(GetUniformLocation, PFN_GetUniformLocation);
GLFN(EnableVertexAttribArray, PFN_EnableVertexAttribArray);
GLFN(VertexAttribPointer, PFN_VertexAttribPointer);
GLFN(GenBuffers, PFN_GenBuffers);
GLFN(BindBuffer, PFN_BindBuffer);
GLFN(BufferData, PFN_BufferData);
GLFN(ActiveTexture, PFN_ActiveTexture);
GLFN(BindTexture, PFN_BindTexture);
GLFN(TexImage2D, PFN_TexImage2D);
GLFN(TexParameteri, PFN_TexParameteri);
GLFN(Uniform1i, PFN_Uniform1i);
GLFN(Viewport, PFN_Viewport);
GLFN(ClearColor, PFN_ClearColor);
GLFN(Clear, PFN_Clear);
GLFN(DrawArrays, PFN_DrawArrays);
GLFN(DeleteTextures, PFN_DeleteTextures);
GLFN(DeleteProgram, PFN_DeleteProgram);
GLFN(PixelStorei, PFN_PixelStorei);
GLFN(GenTextures, PFN_GenTextures);
GLFN(Enable, PFN_Enable);
GLFN(Disable, PFN_Disable);
GLFN(BlendFunc, PFN_BlendFunc);
#undef GLFN

template <typename T>
bool loadFn(T& fn, const char* name)
{
	fn = (T)SDL_GL_GetProcAddress(name);
	if (!fn) btLog("topgl: missing GL symbol %s", name);
	return fn != nullptr;
}

GLuint gProg = 0, gVbo = 0, gTex = 0, gOvTex = 0;
GLint gPos = -1, gUv = -1, gSampler = -1;
bool gInit = false, gOk = false;
int gTexW = 0, gTexH = 0, gOvW = 0, gOvH = 0;
bool gHasOv = false;

GLuint compile(GLenum type, const char* src)
{
	GLuint sh = p_CreateShader(type);
	if (!sh) return 0;
	p_ShaderSource(sh, 1, &src, nullptr);
	p_CompileShader(sh);
	GLint ok = 0;
	p_GetShaderiv(sh, GL_COMPILE_STATUS, &ok);
	if (!ok) btLog("topgl: shader compile failed");
	return ok ? sh : 0;
}

void drawQuad(GLuint tex, float x0, float y0, float x1, float y1)
{
	// top-left, top-right, bottom-left, bottom-right (uv v=0 is the image's top row after upload)
	const float v[] = {
		x0, y1, 0.f, 0.f,
		x1, y1, 1.f, 0.f,
		x0, y0, 0.f, 1.f,
		x1, y0, 1.f, 1.f,
	};
	p_BindBuffer(GL_ARRAY_BUFFER, gVbo);
	p_BufferData(GL_ARRAY_BUFFER, (long)sizeof v, v, GL_STATIC_DRAW);
	p_UseProgram(gProg);
	p_EnableVertexAttribArray((GLuint)gPos);
	p_VertexAttribPointer((GLuint)gPos, 2, GL_FLOAT, 0, 16, (const void*)0);
	p_EnableVertexAttribArray((GLuint)gUv);
	p_VertexAttribPointer((GLuint)gUv, 2, GL_FLOAT, 0, 16, (const void*)8);
	p_ActiveTexture(GL_TEXTURE0);
	p_BindTexture(GL_TEXTURE_2D, tex);
	p_Uniform1i(gSampler, 0);
	p_DrawArrays(GL_TRIANGLE_STRIP, 0, 4);
}

} // namespace

bool topGlInit()
{
	if (gInit) return gOk;
	gInit = true;
	bool ok = true;
	ok &= loadFn(p_CreateShader, "glCreateShader");
	ok &= loadFn(p_ShaderSource, "glShaderSource");
	ok &= loadFn(p_CompileShader, "glCompileShader");
	ok &= loadFn(p_GetShaderiv, "glGetShaderiv");
	ok &= loadFn(p_CreateProgram, "glCreateProgram");
	ok &= loadFn(p_AttachShader, "glAttachShader");
	ok &= loadFn(p_LinkProgram, "glLinkProgram");
	ok &= loadFn(p_GetProgramiv, "glGetProgramiv");
	ok &= loadFn(p_UseProgram, "glUseProgram");
	ok &= loadFn(p_GetAttribLocation, "glGetAttribLocation");
	ok &= loadFn(p_GetUniformLocation, "glGetUniformLocation");
	ok &= loadFn(p_EnableVertexAttribArray, "glEnableVertexAttribArray");
	ok &= loadFn(p_VertexAttribPointer, "glVertexAttribPointer");
	ok &= loadFn(p_GenBuffers, "glGenBuffers");
	ok &= loadFn(p_BindBuffer, "glBindBuffer");
	ok &= loadFn(p_BufferData, "glBufferData");
	ok &= loadFn(p_ActiveTexture, "glActiveTexture");
	ok &= loadFn(p_BindTexture, "glBindTexture");
	ok &= loadFn(p_TexImage2D, "glTexImage2D");
	ok &= loadFn(p_TexParameteri, "glTexParameteri");
	ok &= loadFn(p_Uniform1i, "glUniform1i");
	ok &= loadFn(p_Viewport, "glViewport");
	ok &= loadFn(p_ClearColor, "glClearColor");
	ok &= loadFn(p_Clear, "glClear");
	ok &= loadFn(p_DrawArrays, "glDrawArrays");
	ok &= loadFn(p_DeleteTextures, "glDeleteTextures");
	ok &= loadFn(p_DeleteProgram, "glDeleteProgram");
	ok &= loadFn(p_PixelStorei, "glPixelStorei");
	ok &= loadFn(p_GenTextures, "glGenTextures");
	ok &= loadFn(p_Enable, "glEnable");
	ok &= loadFn(p_Disable, "glDisable");
	ok &= loadFn(p_BlendFunc, "glBlendFunc");
	if (!ok) return gOk = false;
	static const char* vs = "attribute vec2 aPos; attribute vec2 aUv; varying vec2 vUv;"
	                        "void main(){ gl_Position=vec4(aPos,0.0,1.0); vUv=aUv; }";
	static const char* fs = "precision mediump float; varying vec2 vUv; uniform sampler2D uTex;"
	                        "void main(){ gl_FragColor=texture2D(uTex,vUv); }";
	GLuint v = compile(GL_VERTEX_SHADER, vs), f = compile(GL_FRAGMENT_SHADER, fs);
	if (!v || !f) return gOk = false;
	gProg = p_CreateProgram();
	if (!gProg) return gOk = false;
	p_AttachShader(gProg, v);
	p_AttachShader(gProg, f);
	p_LinkProgram(gProg);
	GLint linked = 0;
	p_GetProgramiv(gProg, GL_LINK_STATUS, &linked);
	if (!linked) { btLog("topgl: program link failed"); return gOk = false; }
	gPos = p_GetAttribLocation(gProg, "aPos");
	gUv = p_GetAttribLocation(gProg, "aUv");
	gSampler = p_GetUniformLocation(gProg, "uTex");
	p_GenBuffers(1, &gVbo);
	p_GenTextures(1, &gTex);
	p_GenTextures(1, &gOvTex);
	gOk = true;
	btLog("topgl: GLES2 artwork renderer ready");
	return gOk;
}

void topGlShutdown()
{
	if (gTex && p_DeleteTextures) p_DeleteTextures(1, &gTex);
	if (gOvTex && p_DeleteTextures) p_DeleteTextures(1, &gOvTex);
	if (gProg && p_DeleteProgram) p_DeleteProgram(gProg);
	gTex = gOvTex = gProg = gVbo = 0;
	gHasOv = false;
	gOk = gInit = false;
}

void topGlClear()
{
	if (!gOk) return;
	int w = 0, h = 0;
	SDL_Window* win = SDL_GL_GetCurrentWindow();
	if (win) SDL_GL_GetDrawableSize(win, &w, &h);
	if (w <= 0 || h <= 0) return;
	p_Viewport(0, 0, w, h);
	p_ClearColor(0.025f, 0.031f, 0.047f, 1.f);
	p_Clear(GL_COLOR_BUFFER_BIT);
}

void topGlShowRGBA(const uint8_t* rgba, int w, int h)
{
	if (gOk) p_Disable(GL_BLEND);
	if (!gOk || !rgba || w <= 0 || h <= 0) { topGlClear(); topGlDrawOverlay(); return; }
	int dw = 0, dh = 0;
	SDL_Window* win = SDL_GL_GetCurrentWindow();
	if (win) SDL_GL_GetDrawableSize(win, &dw, &dh);
	if (dw <= 0 || dh <= 0) return;
	p_Viewport(0, 0, dw, dh);
	p_ClearColor(0.025f, 0.031f, 0.047f, 1.f);
	p_Clear(GL_COLOR_BUFFER_BIT);
	p_ActiveTexture(GL_TEXTURE0);
	p_BindTexture(GL_TEXTURE_2D, gTex);
	p_PixelStorei(GL_UNPACK_ALIGNMENT, 1);
	p_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	p_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	p_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	p_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	p_TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	gTexW = w;
	gTexH = h;
	float srcAspect = (float)w / (float)h;
	float dstAspect = (float)dw / (float)dh;
	float hx = 1.f, hy = 1.f;
	if (dstAspect > srcAspect) hx = srcAspect / dstAspect;
	else hy = dstAspect / srcAspect;
	drawQuad(gTex, -hx, -hy, hx, hy);
	topGlDrawOverlay();
}

void topGlSetOverlay(const uint8_t* rgba, int w, int h)
{
	if (!gOk) return;
	if (!rgba || w <= 0 || h <= 0) { gHasOv = false; return; }
	p_ActiveTexture(GL_TEXTURE0);
	p_BindTexture(GL_TEXTURE_2D, gOvTex);
	p_PixelStorei(GL_UNPACK_ALIGNMENT, 1);
	p_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_LINEAR);
	p_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_LINEAR);
	p_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_S, GL_CLAMP_TO_EDGE);
	p_TexParameteri(GL_TEXTURE_2D, GL_TEXTURE_WRAP_T, GL_CLAMP_TO_EDGE);
	p_TexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, w, h, 0, GL_RGBA, GL_UNSIGNED_BYTE, rgba);
	gOvW = w;
	gOvH = h;
	gHasOv = true;
}

void topGlDrawOverlay()
{
	if (!gOk || !gHasOv) return;
	int dw = 0, dh = 0;
	SDL_Window* win = SDL_GL_GetCurrentWindow();
	if (!win) return;
	SDL_GL_GetDrawableSize(win, &dw, &dh);
	if (dw <= 0 || dh <= 0) return;
	p_Viewport(0, 0, dw, dh);
	p_Enable(GL_BLEND);
	p_BlendFunc(GL_SRC_ALPHA, GL_ONE_MINUS_SRC_ALPHA);
	drawQuad(gOvTex, -1.f, -1.f, 1.f, 1.f);
	p_Disable(GL_BLEND);
}
