/*  QRXGLContext.cpp: the OpenGL context of Quesa on QRX OS One 64 (QUESA_OS_QRX).

    Pixmap draw contexts (kQ3DrawContextTypePixmap) render into a framebuffer object of the pane's
    size; at the end of every frame (SwapBuffers) the pixels are read back into the pixmap's memory,
    top row first, in the pixmap's pixel type and byte order, so the caller can copy them into a Mac
    window (CopyBits) itself. No window system is involved.

    Where the GL context comes from:
      - m68k64 (QRX OS One 64): the GL 3.3 core door of the 68100EC64 board (HOST_CALL service 13,
        tools/qrxgl68k/guest/qgl3.c). The host's GPU draws; framebuffer 0 of a door context is a
        host FBO, ours is a second FBO in the same context. The door passes buffer data through as
        bytes in the host's (little-endian) order, so glBufferData/glBufferSubData are wrapped
        here and swap 32-bit words (Quesa's vertex data is all GL_FLOAT, its indices
        GL_UNSIGNED_INT). Pixel transfers are big endian for the guest already (the door runs
        them with the swap-bytes pixel store on).
      - macOS (not compiled yet): CGL, 3.2 core profile, no drawable.
      - everything else (Linux, the host library and its test): EGL with the desktop OpenGL API on a surfaceless
        (EGL_MESA_platform_surfaceless) or default display, OpenGL 3.2 core profile, no surface.

    Quesa needs OpenGL 3.2 core (its shaders are GLSL 150 core), which is why the GL 2.1 door
    (service 8) is not used.

    Copyright (c) 2026, the QRX OS One project. Same license as Quesa (BSD 3-clause).
*/
#include "GLPrefix.h"
#include "GLDrawContext.h"
#include "GLGPUSharing.h"
#include "GLUtils.h"
#include "QuesaDrawContext.h"

#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <exception>
#include <set>
#include <vector>

#if !QUESA_OS_QRX
	#error "QRXGLContext.cpp is the context of QUESA_OS_QRX builds"
#endif

#if defined(QRXGL_USE_DOOR) || defined(__m68k64__) || defined(__AROS__)
	#define QRXGL_DOOR		1
	extern "C" {
	#include "qgl3.h"
	}
#else
	#define QRXGL_DOOR		0
	#if defined(__APPLE__)
		#include <OpenGL/OpenGL.h>
		#include <dlfcn.h>
	#else
		#include <EGL/egl.h>
		#include <EGL/eglext.h>
	#endif
#endif

#ifndef GL_FRAMEBUFFER
	#define GL_FRAMEBUFFER						0x8D40
	#define GL_RENDERBUFFER						0x8D41
	#define GL_COLOR_ATTACHMENT0				0x8CE0
	#define GL_DEPTH_ATTACHMENT					0x8D00
	#define GL_STENCIL_ATTACHMENT				0x8D20
	#define GL_FRAMEBUFFER_COMPLETE				0x8CD5
	#define GL_MAX_RENDERBUFFER_SIZE			0x84E8
#endif
#ifndef GL_DEPTH_STENCIL_ATTACHMENT
	#define GL_DEPTH_STENCIL_ATTACHMENT			0x821A
#endif
#ifndef GL_DEPTH24_STENCIL8
	#define GL_DEPTH24_STENCIL8					0x88F0
#endif
#ifndef GL_UNSIGNED_INT_8_8_8_8
	#define GL_UNSIGNED_INT_8_8_8_8				0x8035
#endif
#ifndef GL_UNSIGNED_INT_8_8_8_8_REV
	#define GL_UNSIGNED_INT_8_8_8_8_REV			0x8367
#endif
#ifndef GL_UNSIGNED_SHORT_1_5_5_5_REV
	#define GL_UNSIGNED_SHORT_1_5_5_5_REV		0x8366
#endif
#ifndef GL_UNSIGNED_SHORT_5_6_5
	#define GL_UNSIGNED_SHORT_5_6_5				0x8363
#endif
#ifndef GL_BGRA
	#define GL_BGR								0x80E0
	#define GL_BGRA								0x80E1
#endif

#ifndef APIENTRY
	#define APIENTRY
#endif

static bool qrxgl_debug()
{
	static int sDebug = -1;
	if (sDebug < 0)
		sDebug = (getenv( "QRX_QD3D_DEBUG" ) != nullptr) ? 1 : 0;
	return sDebug != 0;
}

#define QRX_LOG(...)	do { if (qrxgl_debug()) { std::fprintf( stderr, "[qd3d-gl] " __VA_ARGS__ ); std::fputc( '\n', stderr ); } } while (0)




//=============================================================================
//		The native context: the GL door or EGL
//-----------------------------------------------------------------------------
#pragma mark -
#if QRXGL_DOOR

typedef void (APIENTRY* BufferDataProc)( GLenum, GLsizeiptr, const void*, GLenum );
typedef void (APIENTRY* BufferSubDataProc)( GLenum, GLintptr, GLsizeiptr, const void* );
static BufferDataProc		sRealBufferData;
static BufferSubDataProc	sRealBufferSubData;

/*
	The door hands buffer data to the host as bytes, and the host is little endian. Everything Quesa
	puts into buffer objects is made of 32-bit values (GL_FLOAT attributes, GL_UNSIGNED_INT indices),
	so swapping each 32-bit word gives the host what it expects.
*/
static const void* qrxgl_swap32( const void* inData, GLsizeiptr inSize, std::vector<TQ3Uns32>& ioBuf )
{
	if (inData == nullptr)
		return nullptr;
	size_t words = (size_t)(inSize + 3) / 4;
	ioBuf.resize( words );
	std::memcpy( ioBuf.data(), inData, (size_t)inSize );
	for (size_t i = 0; i < words; ++i)
		ioBuf[i] = __builtin_bswap32( ioBuf[i] );
	return ioBuf.data();
}

static void APIENTRY qrxgl_BufferData( GLenum target, GLsizeiptr size, const void* data, GLenum usage )
{
	std::vector<TQ3Uns32> buf;
	sRealBufferData( target, size, qrxgl_swap32( data, size, buf ), usage );
}

static void APIENTRY qrxgl_BufferSubData( GLenum target, GLintptr offset, GLsizeiptr size, const void* data )
{
	std::vector<TQ3Uns32> buf;
	sRealBufferSubData( target, offset, size, qrxgl_swap32( data, size, buf ) );
}

static void* native_proc( const char* name )
{
	if ( (std::strcmp( name, "glBufferData" ) == 0) || (std::strcmp( name, "glBufferDataARB" ) == 0) )
	{
		sRealBufferData = (BufferDataProc) qgl3_GetProcAddress( "glBufferData" );
		return sRealBufferData ? (void*) qrxgl_BufferData : nullptr;
	}
	if ( (std::strcmp( name, "glBufferSubData" ) == 0) || (std::strcmp( name, "glBufferSubDataARB" ) == 0) )
	{
		sRealBufferSubData = (BufferSubDataProc) qgl3_GetProcAddress( "glBufferSubData" );
		return sRealBufferSubData ? (void*) qrxgl_BufferSubData : nullptr;
	}
	return qgl3_GetProcAddress( name );
}

static void* native_create( void* inShare, int inWidth, int inHeight )
{
	if (!qgl3_available())
	{
		QRX_LOG( "no GL 3.3 door in this engine" );
		return nullptr;
	}
	qgl3_context* ctx = qgl3_create_context( static_cast<qgl3_context*>( inShare ) );
	if (ctx == nullptr)
		return nullptr;
	// framebuffer 0 of the door context: not drawn to, the FBO of QRXGLContext is
	if ( !qgl3_make_current( ctx ) || !qgl3_resize( inWidth, inHeight ) )
	{
		qgl3_destroy_context( ctx );
		return nullptr;
	}
	return ctx;
}

static bool native_make_current( void* inCtx, bool inForce )
{
	qgl3_context* ctx = static_cast<qgl3_context*>( inCtx );
	if (!inForce && qgl3_current() == ctx)
		return true;
	return qgl3_make_current( ctx ) != 0;
}

static void native_destroy( void* inCtx )
{
	qgl3_context* ctx = static_cast<qgl3_context*>( inCtx );
	if (qgl3_current() == ctx)
		qgl3_make_current( nullptr );
	qgl3_destroy_context( ctx );
}

#elif defined(__APPLE__) // CGL (macOS host, e.g. the ARMithlon engine on Apple Silicon)

/*
	Not yet compiled on a Mac: written after the CGL code of the engine's GL doors
	(full68k/qrx_gl68k.c, qrx_gl3.c). A 3.2 core context without a drawable; Quesa draws into the
	FBO of QRXGLContext.
*/
static void* native_proc( const char* name )
{
	return dlsym( RTLD_DEFAULT, name );
}

static void* native_create( void* inShare, int /*inWidth*/, int /*inHeight*/ )
{
	CGLPixelFormatAttribute attribs[] = {
		kCGLPFAOpenGLProfile, (CGLPixelFormatAttribute) kCGLOGLPVersion_3_2_Core,
		kCGLPFAAccelerated, kCGLPFAColorSize, (CGLPixelFormatAttribute) 24,
		kCGLPFAAlphaSize, (CGLPixelFormatAttribute) 8, (CGLPixelFormatAttribute) 0 };
	CGLPixelFormatObj pf = nullptr;
	GLint npf = 0;
	if ( (CGLChoosePixelFormat( attribs, &pf, &npf ) != kCGLNoError) || (pf == nullptr) )
	{
		QRX_LOG( "no CGL pixel format" );
		return nullptr;
	}
	CGLContextObj ctx = nullptr;
	CGLError err = CGLCreateContext( pf, static_cast<CGLContextObj>( inShare ), &ctx );
	CGLReleasePixelFormat( pf );
	if ( (err != kCGLNoError) || (ctx == nullptr) )
	{
		QRX_LOG( "CGLCreateContext: %d", (int) err );
		return nullptr;
	}
	CGLSetCurrentContext( ctx );
	return ctx;
}

static bool native_make_current( void* inCtx, bool inForce )
{
	CGLContextObj ctx = static_cast<CGLContextObj>( inCtx );
	if (!inForce && CGLGetCurrentContext() == ctx)
		return true;
	return CGLSetCurrentContext( ctx ) == kCGLNoError;
}

static void native_destroy( void* inCtx )
{
	CGLContextObj ctx = static_cast<CGLContextObj>( inCtx );
	if (CGLGetCurrentContext() == ctx)
		CGLSetCurrentContext( nullptr );
	CGLDestroyContext( ctx );
}

#else // EGL

struct EGLNative
{
	EGLContext	context;
	EGLSurface	surface;	// a 1x1 pbuffer where surfaceless contexts are not offered
};

static EGLDisplay	sDisplay = EGL_NO_DISPLAY;
static EGLConfig	sConfig = nullptr;
static bool			sSurfaceless = false;

static bool egl_has_extension( const char* inList, const char* inName )
{
	if (inList == nullptr)
		return false;
	size_t n = std::strlen( inName );
	for (const char* p = inList; (p = std::strstr( p, inName )) != nullptr; p += n)
		if ( ((p == inList) || (p[-1] == ' ')) && ((p[n] == ' ') || (p[n] == '\0')) )
			return true;
	return false;
}

static bool egl_init()
{
	if (sDisplay != EGL_NO_DISPLAY)
		return true;
	EGLint major = 0, minor = 0;
	EGLDisplay dpy = EGL_NO_DISPLAY;
	const char* clientExt = eglQueryString( EGL_NO_DISPLAY, EGL_EXTENSIONS );
	PFNEGLGETPLATFORMDISPLAYEXTPROC getPlatformDisplay =
		(PFNEGLGETPLATFORMDISPLAYEXTPROC) eglGetProcAddress( "eglGetPlatformDisplayEXT" );
	if ( (getPlatformDisplay != nullptr) && egl_has_extension( clientExt, "EGL_MESA_platform_surfaceless" ) )
	{
		dpy = getPlatformDisplay( EGL_PLATFORM_SURFACELESS_MESA, EGL_DEFAULT_DISPLAY, nullptr );
		if ( (dpy != EGL_NO_DISPLAY) && !eglInitialize( dpy, &major, &minor ) )
			dpy = EGL_NO_DISPLAY;
	}
	if (dpy == EGL_NO_DISPLAY)
	{
		dpy = eglGetDisplay( EGL_DEFAULT_DISPLAY );
		if ( (dpy != EGL_NO_DISPLAY) && !eglInitialize( dpy, &major, &minor ) )
			dpy = EGL_NO_DISPLAY;
	}
	if (dpy == EGL_NO_DISPLAY)
	{
		QRX_LOG( "no EGL display" );
		return false;
	}
	if (!eglBindAPI( EGL_OPENGL_API ))
	{
		QRX_LOG( "EGL has no desktop OpenGL" );
		eglTerminate( dpy );
		return false;
	}
	sSurfaceless = egl_has_extension( eglQueryString( dpy, EGL_EXTENSIONS ), "EGL_KHR_surfaceless_context" );
	const EGLint attribs[] = {
		EGL_RENDERABLE_TYPE, EGL_OPENGL_BIT,
		EGL_SURFACE_TYPE, sSurfaceless ? 0 : EGL_PBUFFER_BIT,
		EGL_NONE };
	EGLint n = 0;
	if (!eglChooseConfig( dpy, attribs, &sConfig, 1, &n ) || (n < 1))
	{
		QRX_LOG( "no EGL config for OpenGL" );
		eglTerminate( dpy );
		return false;
	}
	sDisplay = dpy;
	QRX_LOG( "EGL %d.%d, %s, surfaceless %d", major, minor, eglQueryString( dpy, EGL_VENDOR ), sSurfaceless );
	return true;
}

static void* native_proc( const char* name )
{
	return (void*) eglGetProcAddress( name );
}

static void* native_create( void* inShare, int /*inWidth*/, int /*inHeight*/ )
{
	if (!egl_init())
		return nullptr;
	eglBindAPI( EGL_OPENGL_API );
	const EGLint attribs[] = {
		EGL_CONTEXT_MAJOR_VERSION, 3,
		EGL_CONTEXT_MINOR_VERSION, 2,
		EGL_CONTEXT_OPENGL_PROFILE_MASK, EGL_CONTEXT_OPENGL_CORE_PROFILE_BIT,
		EGL_NONE };
	EGLContext share = (inShare != nullptr) ? static_cast<EGLNative*>( inShare )->context : EGL_NO_CONTEXT;
	EGLContext ctx = eglCreateContext( sDisplay, sConfig, share, attribs );
	if (ctx == EGL_NO_CONTEXT)
	{
		QRX_LOG( "eglCreateContext: 0x%x", eglGetError() );
		return nullptr;
	}
	EGLSurface surf = EGL_NO_SURFACE;
	if (!sSurfaceless)
	{
		const EGLint pb[] = { EGL_WIDTH, 1, EGL_HEIGHT, 1, EGL_NONE };
		surf = eglCreatePbufferSurface( sDisplay, sConfig, pb );
		if (surf == EGL_NO_SURFACE)
		{
			eglDestroyContext( sDisplay, ctx );
			return nullptr;
		}
	}
	if (!eglMakeCurrent( sDisplay, surf, surf, ctx ))
	{
		QRX_LOG( "eglMakeCurrent: 0x%x", eglGetError() );
		if (surf != EGL_NO_SURFACE)
			eglDestroySurface( sDisplay, surf );
		eglDestroyContext( sDisplay, ctx );
		return nullptr;
	}
	EGLNative* nat = new EGLNative;
	nat->context = ctx;
	nat->surface = surf;
	return nat;
}

static bool native_make_current( void* inCtx, bool inForce )
{
	EGLNative* nat = static_cast<EGLNative*>( inCtx );
	if (!inForce && eglGetCurrentContext() == nat->context)
		return true;
	return eglMakeCurrent( sDisplay, nat->surface, nat->surface, nat->context ) == EGL_TRUE;
}

static void native_destroy( void* inCtx )
{
	EGLNative* nat = static_cast<EGLNative*>( inCtx );
	if (eglGetCurrentContext() == nat->context)
		eglMakeCurrent( sDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT );
	if (nat->surface != EGL_NO_SURFACE)
		eglDestroySurface( sDisplay, nat->surface );
	eglDestroyContext( sDisplay, nat->context );
	delete nat;
}

#endif // QRXGL_DOOR




//=============================================================================
//		QRXGLContext
//-----------------------------------------------------------------------------
#pragma mark -
typedef void (APIENTRY* GenFramebuffersProc)( GLsizei, GLuint* );
typedef void (APIENTRY* DeleteFramebuffersProc)( GLsizei, const GLuint* );
typedef void (APIENTRY* BindFramebufferProc)( GLenum, GLuint );
typedef void (APIENTRY* GenRenderbuffersProc)( GLsizei, GLuint* );
typedef void (APIENTRY* DeleteRenderbuffersProc)( GLsizei, const GLuint* );
typedef void (APIENTRY* BindRenderbufferProc)( GLenum, GLuint );
typedef void (APIENTRY* RenderbufferStorageProc)( GLenum, GLenum, GLsizei, GLsizei );
typedef void (APIENTRY* FramebufferRenderbufferProc)( GLenum, GLenum, GLenum, GLuint );
typedef GLenum (APIENTRY* CheckFramebufferStatusProc)( GLenum );

class QRXGLContext : public CQ3GLContext
{
public:
						QRXGLContext( TQ3DrawContextObject theDrawContext,
									TQ3Uns32 depthBits,
									TQ3Uns32 stencilBits,
									TQ3Boolean shareTextures );
	virtual				~QRXGLContext();

	virtual void		SwapBuffers();
	virtual void		SetCurrentBase( TQ3Boolean inForceSet );
	virtual void		SetCurrent( TQ3Boolean inForceSet );
	virtual bool		UpdateWindowSize();

	void*				Native() const { return mNative; }

	static std::set<QRXGLContext*>	sAll;

private:
	bool				AllocateBuffers( TQ3Uns32 inWidth, TQ3Uns32 inHeight );
	void				DeleteBuffers();

	void*				mNative;
	GLuint				mFBO;
	GLuint				mColorRB;
	GLuint				mDepthRB;
	TQ3Uns32			mWidth;
	TQ3Uns32			mHeight;
	TQ3Uns32			mDepthBits;
	TQ3Uns32			mStencilBits;

	GenFramebuffersProc			mGenFramebuffers;
	DeleteFramebuffersProc		mDeleteFramebuffers;
	GenRenderbuffersProc		mGenRenderbuffers;
	DeleteRenderbuffersProc		mDeleteRenderbuffers;
	BindRenderbufferProc		mBindRenderbuffer;
	RenderbufferStorageProc		mRenderbufferStorage;
	FramebufferRenderbufferProc	mFramebufferRenderbuffer;
	CheckFramebufferStatusProc	mCheckFramebufferStatus;
};

std::set<QRXGLContext*>	QRXGLContext::sAll;


static void qrxgl_pane_size( TQ3DrawContextObject inDC, TQ3Uns32& outWidth, TQ3Uns32& outHeight )
{
	TQ3Area pane;
	Q3DrawContext_GetPane( inDC, &pane );	// the whole pixmap when the pane is off
	float w = pane.max.x - pane.min.x;
	float h = pane.max.y - pane.min.y;
	outWidth = (w > 0.0f) ? static_cast<TQ3Uns32>( w + 0.5f ) : 0;
	outHeight = (h > 0.0f) ? static_cast<TQ3Uns32>( h + 0.5f ) : 0;
}


/*
	How the pixmap's pixels are written by glReadPixels. Packed types are in the byte order of the
	machine; a pixmap in the other order gets the reversed packed type (32 bit) or the swap-bytes
	pixel store (16 bit).
*/
static bool qrxgl_pixel_format( const TQ3Pixmap& inPix, GLenum& outFormat, GLenum& outType, GLint& outSwap )
{
	const TQ3Endian hostOrder = QUESA_HOST_IS_BIG_ENDIAN ? kQ3EndianBig : kQ3EndianLittle;
	const bool native = (inPix.byteOrder == hostOrder);
	outSwap = GL_FALSE;
	switch (inPix.pixelSize)
	{
		case 32:
			if ( (inPix.pixelType != kQ3PixelTypeARGB32) && (inPix.pixelType != kQ3PixelTypeRGB32) )
				return false;
			outFormat = GL_BGRA;
			outType = native ? GL_UNSIGNED_INT_8_8_8_8_REV : GL_UNSIGNED_INT_8_8_8_8;
			return true;

		case 24:
			if (inPix.pixelType != kQ3PixelTypeRGB24)
				return false;
			outFormat = (inPix.byteOrder == kQ3EndianBig) ? GL_RGB : GL_BGR;
			outType = GL_UNSIGNED_BYTE;
			return true;

		case 16:
			if ( (inPix.pixelType == kQ3PixelTypeRGB16) || (inPix.pixelType == kQ3PixelTypeARGB16) )
			{
				outFormat = GL_BGRA;
				outType = GL_UNSIGNED_SHORT_1_5_5_5_REV;
			}
			else if (inPix.pixelType == kQ3PixelTypeRGB16_565)
			{
				outFormat = GL_RGB;
				outType = GL_UNSIGNED_SHORT_5_6_5;
			}
			else
				return false;
			outSwap = native ? GL_FALSE : GL_TRUE;
			return true;
	}
	return false;
}


QRXGLContext::QRXGLContext( TQ3DrawContextObject theDrawContext,
							TQ3Uns32 depthBits,
							TQ3Uns32 stencilBits,
							TQ3Boolean shareTextures )
	: CQ3GLContext( theDrawContext )
	, mNative( nullptr )
	, mFBO( 0 )
	, mColorRB( 0 )
	, mDepthRB( 0 )
	, mWidth( 0 )
	, mHeight( 0 )
	, mDepthBits( depthBits )
	, mStencilBits( stencilBits )
{
	if (Q3DrawContext_GetType( theDrawContext ) != kQ3DrawContextTypePixmap)
		throw std::exception();

	TQ3Pixmap pix;
	GLenum format, type;
	GLint swap;
	if ( (Q3PixmapDrawContext_GetPixmap( theDrawContext, &pix ) != kQ3Success) ||
		(pix.image == nullptr) || !qrxgl_pixel_format( pix, format, type, swap ) )
	{
		QRX_LOG( "pixmap format not supported (%u bits, type %d)", (unsigned) pix.pixelSize, (int) pix.pixelType );
		throw std::exception();
	}

	TQ3Uns32 w, h;
	qrxgl_pane_size( theDrawContext, w, h );
	if ( (w == 0) || (h == 0) )
		throw std::exception();

	// Share textures and buffers with an earlier context of ours
	QRXGLContext* shareWith = nullptr;
	if (shareTextures)
	{
		for (TQ3GLContext base = GLGPUSharing_GetNextSharingBase( nullptr ); base != nullptr;
			base = GLGPUSharing_GetNextSharingBase( base ))
		{
			if (sAll.count( static_cast<QRXGLContext*>( static_cast<CQ3GLContext*>( base ) ) ))
			{
				shareWith = static_cast<QRXGLContext*>( static_cast<CQ3GLContext*>( base ) );
				break;
			}
		}
	}

	mNative = native_create( shareWith ? shareWith->mNative : nullptr, (int) w, (int) h );
	if (mNative == nullptr)
		throw std::exception();

	QRX_LOG( "GL_VERSION %s, GL_RENDERER %s", glGetString( GL_VERSION ), glGetString( GL_RENDERER ) );

	mGenFramebuffers			= (GenFramebuffersProc) QRXGL_GetProcAddress( "glGenFramebuffers" );
	mDeleteFramebuffers			= (DeleteFramebuffersProc) QRXGL_GetProcAddress( "glDeleteFramebuffers" );
	bindFrameBufferFunc			= QRXGL_GetProcAddress( "glBindFramebuffer" );
	mGenRenderbuffers			= (GenRenderbuffersProc) QRXGL_GetProcAddress( "glGenRenderbuffers" );
	mDeleteRenderbuffers		= (DeleteRenderbuffersProc) QRXGL_GetProcAddress( "glDeleteRenderbuffers" );
	mBindRenderbuffer			= (BindRenderbufferProc) QRXGL_GetProcAddress( "glBindRenderbuffer" );
	mRenderbufferStorage		= (RenderbufferStorageProc) QRXGL_GetProcAddress( "glRenderbufferStorage" );
	mFramebufferRenderbuffer	= (FramebufferRenderbufferProc) QRXGL_GetProcAddress( "glFramebufferRenderbuffer" );
	mCheckFramebufferStatus		= (CheckFramebufferStatusProc) QRXGL_GetProcAddress( "glCheckFramebufferStatus" );
	if ( !mGenFramebuffers || !mDeleteFramebuffers || !bindFrameBufferFunc || !mGenRenderbuffers ||
		!mDeleteRenderbuffers || !mBindRenderbuffer || !mRenderbufferStorage ||
		!mFramebufferRenderbuffer || !mCheckFramebufferStatus )
	{
		QRX_LOG( "no framebuffer objects" );
		native_destroy( mNative );
		throw std::exception();
	}

	if (!AllocateBuffers( w, h ))
	{
		DeleteBuffers();
		native_destroy( mNative );
		throw std::exception();
	}

	sAll.insert( this );
	GLGPUSharing_AddContext( this, shareWith );

	SetCurrent( kQ3True );
}


QRXGLContext::~QRXGLContext()
{
	sAll.erase( this );
	if (mNative != nullptr)
	{
		native_make_current( mNative, false );
		DeleteBuffers();
		native_destroy( mNative );
	}
}


bool QRXGLContext::AllocateBuffers( TQ3Uns32 inWidth, TQ3Uns32 inHeight )
{
	GLint maxSize = 0;
	glGetIntegerv( GL_MAX_RENDERBUFFER_SIZE, &maxSize );
	if ( (maxSize > 0) && ((inWidth > (TQ3Uns32) maxSize) || (inHeight > (TQ3Uns32) maxSize)) )
	{
		QRX_LOG( "pane %ux%u bigger than %d", (unsigned) inWidth, (unsigned) inHeight, maxSize );
		return false;
	}

	if (mFBO == 0)
	{
		mGenFramebuffers( 1, &mFBO );
		mGenRenderbuffers( 1, &mColorRB );
		mGenRenderbuffers( 1, &mDepthRB );
	}
	mBindRenderbuffer( GL_RENDERBUFFER, mColorRB );
	mRenderbufferStorage( GL_RENDERBUFFER, GL_RGBA8, (GLsizei) inWidth, (GLsizei) inHeight );
	// One packed depth/stencil buffer serves every depth and stencil request (Quesa's shadows
	// want 8 stencil bits).
	mBindRenderbuffer( GL_RENDERBUFFER, mDepthRB );
	mRenderbufferStorage( GL_RENDERBUFFER, GL_DEPTH24_STENCIL8, (GLsizei) inWidth, (GLsizei) inHeight );
	mBindRenderbuffer( GL_RENDERBUFFER, 0 );

	BindFrameBuffer( GL_FRAMEBUFFER, mFBO );
	mFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_RENDERBUFFER, mColorRB );
	mFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_DEPTH_ATTACHMENT, GL_RENDERBUFFER, mDepthRB );
	mFramebufferRenderbuffer( GL_FRAMEBUFFER, GL_STENCIL_ATTACHMENT, GL_RENDERBUFFER, mDepthRB );
	glDrawBuffer( GL_COLOR_ATTACHMENT0 );
	glReadBuffer( GL_COLOR_ATTACHMENT0 );
	GLenum status = mCheckFramebufferStatus( GL_FRAMEBUFFER );
	if (status != GL_FRAMEBUFFER_COMPLETE)
	{
		QRX_LOG( "framebuffer %ux%u incomplete: 0x%x", (unsigned) inWidth, (unsigned) inHeight, status );
		return false;
	}
	mWidth = inWidth;
	mHeight = inHeight;
	QRX_LOG( "FBO %u: %ux%u, depth/stencil 24/8 (asked %u/%u)", mFBO, (unsigned) inWidth,
		(unsigned) inHeight, (unsigned) mDepthBits, (unsigned) mStencilBits );
	return true;
}


void QRXGLContext::DeleteBuffers()
{
	if (mFBO != 0)
	{
		BindFrameBuffer( GL_FRAMEBUFFER, 0 );
		mDeleteFramebuffers( 1, &mFBO );
		mFBO = 0;
	}
	if (mColorRB != 0)
	{
		mDeleteRenderbuffers( 1, &mColorRB );
		mColorRB = 0;
	}
	if (mDepthRB != 0)
	{
		mDeleteRenderbuffers( 1, &mDepthRB );
		mDepthRB = 0;
	}
}


void QRXGLContext::SetCurrentBase( TQ3Boolean inForceSet )
{
	native_make_current( mNative, inForceSet == kQ3True );
}


void QRXGLContext::SetCurrent( TQ3Boolean inForceSet )
{
	SetCurrentBase( inForceSet );
	if ( (inForceSet == kQ3True) || (GetCurrentFrameBuffer() != mFBO) )
	{
		BindFrameBuffer( GL_FRAMEBUFFER, mFBO );
		glDisable( GL_SCISSOR_TEST );
		glViewport( 0, 0, (GLsizei) mWidth, (GLsizei) mHeight );
	}
}


bool QRXGLContext::UpdateWindowSize()
{
	TQ3Uns32 w, h;
	qrxgl_pane_size( quesaDrawContext, w, h );
	if ( (w == 0) || (h == 0) )
		return false;
	SetCurrentBase( kQ3False );
	if ( (w != mWidth) || (h != mHeight) )
	{
		if (!AllocateBuffers( w, h ))
			return false;	// Quesa builds a new context
	}
	SetCurrent( kQ3True );
	return true;
}


/*
	The end of a frame: the FBO into the pixmap, top row first.
*/
void QRXGLContext::SwapBuffers()
{
	SetCurrent( kQ3False );

	TQ3Pixmap pix;
	if (Q3PixmapDrawContext_GetPixmap( quesaDrawContext, &pix ) != kQ3Success)
		return;
	GLenum format, type;
	GLint swap;
	if ( (pix.image == nullptr) || !qrxgl_pixel_format( pix, format, type, swap ) )
		return;

	TQ3Area pane;
	Q3DrawContext_GetPane( quesaDrawContext, &pane );
	int minX = static_cast<int>( pane.min.x );
	int minY = static_cast<int>( pane.min.y );
	int width = (int) mWidth;
	int height = (int) mHeight;
	// clip to the pixmap
	if (minX < 0) { width += minX; minX = 0; }
	if (minY < 0) { height += minY; minY = 0; }
	if (minX + width > (int) pix.width)
		width = (int) pix.width - minX;
	if (minY + height > (int) pix.height)
		height = (int) pix.height - minY;
	if ( (width <= 0) || (height <= 0) )
		return;

	const int bytesPerPixel = (int) pix.pixelSize / 8;
	TQ3Uns8* dst = static_cast<TQ3Uns8*>( pix.image ) + (size_t) minY * pix.rowBytes +
		(size_t) minX * bytesPerPixel;

	glPixelStorei( GL_PACK_ALIGNMENT, 1 );
	glPixelStorei( GL_PACK_ROW_LENGTH, (GLint) (pix.rowBytes / bytesPerPixel) );
	glPixelStorei( GL_PACK_SKIP_ROWS, 0 );
	glPixelStorei( GL_PACK_SKIP_PIXELS, 0 );
	glPixelStorei( GL_PACK_SWAP_BYTES, swap );
	glReadBuffer( GL_COLOR_ATTACHMENT0 );

	if ( (pix.rowBytes % bytesPerPixel) == 0 )
	{
		// The FBO's top row is its last: read into the pixmap bottom up, then turn it over.
		glReadPixels( 0, (GLint) mHeight - height, width, height, format, type, dst );
		const size_t rowLen = (size_t) width * bytesPerPixel;
		std::vector<TQ3Uns8> tmp( rowLen );
		for (int i = 0, j = height - 1; i < j; ++i, --j)
		{
			TQ3Uns8* a = dst + (size_t) i * pix.rowBytes;
			TQ3Uns8* b = dst + (size_t) j * pix.rowBytes;
			std::memcpy( tmp.data(), a, rowLen );
			std::memcpy( a, b, rowLen );
			std::memcpy( b, tmp.data(), rowLen );
		}
	}
	else
	{
		// rowBytes not a multiple of the pixel size: one row at a time
		glPixelStorei( GL_PACK_ROW_LENGTH, 0 );
		for (int row = 0; row < height; ++row)
			glReadPixels( 0, (GLint) mHeight - 1 - row, width, 1, format, type,
				dst + (size_t) row * pix.rowBytes );
	}

	glPixelStorei( GL_PACK_ROW_LENGTH, 0 );
	glPixelStorei( GL_PACK_SWAP_BYTES, GL_FALSE );
	glPixelStorei( GL_PACK_ALIGNMENT, 4 );
}




//=============================================================================
//		Entry points (declared in GLPrefix.h)
//-----------------------------------------------------------------------------
#pragma mark -
CQ3GLContext* QRXGLContext_New( TQ3DrawContextObject theDrawContext,
								TQ3Uns32 depthBits,
								TQ3Uns32 stencilBits,
								TQ3Boolean shareTextures )
{
	try
	{
		return new QRXGLContext( theDrawContext, depthBits, stencilBits, shareTextures );
	}
	catch (...)
	{
		QRX_LOG( "no context for draw context type 0x%08x",
			(unsigned) Q3DrawContext_GetType( theDrawContext ) );
	}
	return nullptr;
}


void* QRXGL_GetProcAddress( const char* funcName )
{
	return native_proc( funcName );
}


/*
	In place of gluScaleImage (there is no GLU here): a box filter when shrinking, bilinear when
	growing, 8 bits per component, rows aligned to 4 bytes as GLTextureLoader expects.
*/
void QRXGL_ScaleImage( GLenum format,
						TQ3Uns32 srcWidth, TQ3Uns32 srcHeight,
						const TQ3Uns8* srcData,
						TQ3Uns32 dstWidth, TQ3Uns32 dstHeight,
						TQ3Uns8* dstData )
{
	const TQ3Uns32 bpp = ((format == GL_RGBA) || (format == GL_BGRA)) ? 4 : 3;
	const size_t srcRow = 4 * (((size_t) bpp * srcWidth + 3) / 4);
	const size_t dstRow = 4 * (((size_t) bpp * dstWidth + 3) / 4);
	if ( (srcWidth == 0) || (srcHeight == 0) || (dstWidth == 0) || (dstHeight == 0) )
		return;

	const float sx = (float) srcWidth / (float) dstWidth;
	const float sy = (float) srcHeight / (float) dstHeight;
	for (TQ3Uns32 y = 0; y < dstHeight; ++y)
	{
		TQ3Uns8* out = dstData + y * dstRow;
		for (TQ3Uns32 x = 0; x < dstWidth; ++x, out += bpp)
		{
			float acc[4] = { 0, 0, 0, 0 };
			if ( (sx > 1.0f) || (sy > 1.0f) )
			{
				// box: average the source pixels this one covers
				TQ3Uns32 x0 = (TQ3Uns32) (x * sx), x1 = (TQ3Uns32) ((x + 1) * sx);
				TQ3Uns32 y0 = (TQ3Uns32) (y * sy), y1 = (TQ3Uns32) ((y + 1) * sy);
				if (x1 <= x0) x1 = x0 + 1;
				if (y1 <= y0) y1 = y0 + 1;
				if (x1 > srcWidth) x1 = srcWidth;
				if (y1 > srcHeight) y1 = srcHeight;
				for (TQ3Uns32 j = y0; j < y1; ++j)
					for (TQ3Uns32 i = x0; i < x1; ++i)
						for (TQ3Uns32 c = 0; c < bpp; ++c)
							acc[c] += srcData[j * srcRow + i * bpp + c];
				const float n = (float) ((x1 - x0) * (y1 - y0));
				for (TQ3Uns32 c = 0; c < bpp; ++c)
					acc[c] /= n;
			}
			else
			{
				// bilinear
				float fx = (x + 0.5f) * sx - 0.5f, fy = (y + 0.5f) * sy - 0.5f;
				if (fx < 0) fx = 0;
				if (fy < 0) fy = 0;
				TQ3Uns32 i0 = (TQ3Uns32) fx, j0 = (TQ3Uns32) fy;
				TQ3Uns32 i1 = (i0 + 1 < srcWidth) ? i0 + 1 : i0;
				TQ3Uns32 j1 = (j0 + 1 < srcHeight) ? j0 + 1 : j0;
				float ax = fx - i0, ay = fy - j0;
				for (TQ3Uns32 c = 0; c < bpp; ++c)
				{
					float top = srcData[j0 * srcRow + i0 * bpp + c] * (1 - ax) + srcData[j0 * srcRow + i1 * bpp + c] * ax;
					float bot = srcData[j1 * srcRow + i0 * bpp + c] * (1 - ax) + srcData[j1 * srcRow + i1 * bpp + c] * ax;
					acc[c] = top * (1 - ay) + bot * ay;
				}
			}
			for (TQ3Uns32 c = 0; c < bpp; ++c)
				out[c] = (TQ3Uns8) (acc[c] + 0.5f);
		}
	}
}
