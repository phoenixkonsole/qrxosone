/*  qd3d_test: Quesa with a pixmap draw context and the Interactive (OpenGL) renderer.
    Renders a lit, Phong-shaded box and a TriMesh pyramid into a 320x240x32 pixmap (big-endian
    ARGB32 as on the Mac, or the machine's order with -native), writes it as a PPM and checks a few
    pixels: background where nothing is drawn, shaded (non-flat) colour on the objects.

      qd3d_test [out.ppm] [-native] [-frames N]

    Exit status 0: PASS. */
#include <Quesa/Quesa.h>
#include <Quesa/QuesaCamera.h>
#include <Quesa/QuesaDrawContext.h>
#include <Quesa/QuesaGeometry.h>
#include <Quesa/QuesaGroup.h>
#include <Quesa/QuesaLight.h>
#include <Quesa/QuesaMath.h>
#include <Quesa/QuesaRenderer.h>
#include <Quesa/QuesaShader.h>
#include <Quesa/QuesaSet.h>
#include <Quesa/QuesaTransform.h>
#include <Quesa/QuesaView.h>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>

static const TQ3Uns32 kW = 320, kH = 240;

static TQ3GeometryObject make_box()
{
	TQ3BoxData box;
	Q3Point3D_Set( &box.origin, -0.5f, -0.5f, -0.5f );
	Q3Vector3D_Set( &box.orientation, 0.0f, 1.0f, 0.0f );
	Q3Vector3D_Set( &box.majorAxis, 0.0f, 0.0f, 1.0f );
	Q3Vector3D_Set( &box.minorAxis, 1.0f, 0.0f, 0.0f );
	box.faceAttributeSet = nullptr;
	box.boxAttributeSet = Q3AttributeSet_New();
	TQ3ColorRGB red = { 0.9f, 0.15f, 0.1f };
	Q3AttributeSet_Add( box.boxAttributeSet, kQ3AttributeTypeDiffuseColor, &red );
	TQ3GeometryObject g = Q3Box_New( &box );
	Q3Object_Dispose( box.boxAttributeSet );
	return g;
}

static TQ3GeometryObject make_pyramid()
{
	static TQ3Point3D pts[5] = { { 0, 0.6f, 0 }, { -0.4f, -0.3f, -0.4f }, { 0.4f, -0.3f, -0.4f },
		{ 0.4f, -0.3f, 0.4f }, { -0.4f, -0.3f, 0.4f } };
	static TQ3TriMeshTriangleData tris[6] = { { { 0, 4, 3 } }, { { 0, 3, 2 } }, { { 0, 2, 1 } },
		{ { 0, 1, 4 } }, { { 1, 2, 3 } }, { { 1, 3, 4 } } };
	TQ3TriMeshData tm;
	std::memset( &tm, 0, sizeof tm );
	tm.numPoints = 5;
	tm.points = pts;
	tm.numTriangles = 6;
	tm.triangles = tris;
	tm.triMeshAttributeSet = Q3AttributeSet_New();
	TQ3ColorRGB green = { 0.2f, 0.8f, 0.25f };
	Q3AttributeSet_Add( tm.triMeshAttributeSet, kQ3AttributeTypeDiffuseColor, &green );
	Q3BoundingBox_SetFromPoints3D( &tm.bBox, pts, 5, sizeof(TQ3Point3D) );
	TQ3GeometryObject g = Q3TriMesh_New( &tm );
	Q3Object_Dispose( tm.triMeshAttributeSet );
	return g;
}

static void pixel_rgb( const TQ3Pixmap& pix, TQ3Uns32 x, TQ3Uns32 y, int rgb[3] )
{
	const TQ3Uns8* p = (const TQ3Uns8*) pix.image + y * pix.rowBytes + x * 4;
	TQ3Uns32 v = (pix.byteOrder == kQ3EndianBig) ?
		((TQ3Uns32) p[0] << 24 | (TQ3Uns32) p[1] << 16 | (TQ3Uns32) p[2] << 8 | p[3]) :
		((TQ3Uns32) p[3] << 24 | (TQ3Uns32) p[2] << 16 | (TQ3Uns32) p[1] << 8 | p[0]);
	rgb[0] = (v >> 16) & 0xFF;
	rgb[1] = (v >> 8) & 0xFF;
	rgb[2] = v & 0xFF;
}

int main( int argc, char** argv )
{
	const char* out = "qd3d_test.ppm";
	bool native = false;
	int frames = 1;
	for (int i = 1; i < argc; ++i)
	{
		if (!std::strcmp( argv[i], "-native" ))
			native = true;
		else if (!std::strcmp( argv[i], "-frames" ) && i + 1 < argc)
			frames = std::atoi( argv[++i] );
		else
			out = argv[i];
	}

	if (Q3Initialize() != kQ3Success)
	{
		std::printf( "FAIL: Q3Initialize\n" );
		return 20;
	}
	TQ3Uns32 major = 0, minor = 0;
	Q3GetVersion( &major, &minor );
	std::printf( "Quesa %u.%u\n", (unsigned) major, (unsigned) minor );

	// The pixmap: 32-bit ARGB, big endian as a Mac GWorld (or the machine's order)
	const TQ3Uns32 rowBytes = kW * 4 + 16;	// padded rows, as GWorlds often have
	std::vector<TQ3Uns8> image( rowBytes * kH, 0xCD );
	TQ3PixmapDrawContextData pdc;
	std::memset( &pdc, 0, sizeof pdc );
	pdc.drawContextData.clearImageMethod = kQ3ClearMethodWithColor;
	pdc.drawContextData.clearImageColor = { 1.0f, 0.15f, 0.2f, 0.35f };	// A R G B: dark blue
	pdc.drawContextData.paneState = kQ3False;
	pdc.drawContextData.maskState = kQ3False;
	pdc.drawContextData.doubleBufferState = kQ3True;
	pdc.pixmap.image = image.data();
	pdc.pixmap.width = kW;
	pdc.pixmap.height = kH;
	pdc.pixmap.rowBytes = rowBytes;
	pdc.pixmap.pixelSize = 32;
	pdc.pixmap.pixelType = kQ3PixelTypeARGB32;
	pdc.pixmap.bitOrder = kQ3EndianBig;
	pdc.pixmap.byteOrder = native ? (QUESA_HOST_IS_BIG_ENDIAN ? kQ3EndianBig : kQ3EndianLittle) : kQ3EndianBig;
	TQ3DrawContextObject dc = Q3PixmapDrawContext_New( &pdc );

	// Interactive renderer (QUESA_OS_QRX maps it to Quesa's OpenGL renderer)
	TQ3RendererObject renderer = Q3Renderer_NewFromType( kQ3RendererTypeInteractive );
	if (dc == nullptr || renderer == nullptr)
	{
		std::printf( "FAIL: draw context %p, renderer %p\n", (void*) dc, (void*) renderer );
		return 20;
	}
	TQ3ObjectType rt = Q3Renderer_GetType( renderer );
	std::printf( "renderer type '%c%c%c%c'\n", (char) (rt >> 24), (char) (rt >> 16), (char) (rt >> 8), (char) rt );

	// Camera
	TQ3ViewAngleAspectCameraData cam;
	std::memset( &cam, 0, sizeof cam );
	Q3Point3D_Set( &cam.cameraData.placement.cameraLocation, 1.6f, 1.3f, 2.6f );
	Q3Point3D_Set( &cam.cameraData.placement.pointOfInterest, 0.0f, 0.0f, 0.0f );
	Q3Vector3D_Set( &cam.cameraData.placement.upVector, 0.0f, 1.0f, 0.0f );
	cam.cameraData.range.hither = 0.1f;
	cam.cameraData.range.yon = 20.0f;
	cam.cameraData.viewPort.origin.x = -1.0f;
	cam.cameraData.viewPort.origin.y = 1.0f;
	cam.cameraData.viewPort.width = 2.0f;
	cam.cameraData.viewPort.height = 2.0f;
	cam.fov = Q3Math_DegreesToRadians( 45.0f );
	cam.aspectRatioXToY = (float) kW / (float) kH;
	TQ3CameraObject camera = Q3ViewAngleAspectCamera_New( &cam );

	// Lights: ambient + one directional
	TQ3GroupObject lights = Q3LightGroup_New();
	TQ3LightData ambient = { kQ3True, 0.25f, { 1, 1, 1 } };
	TQ3LightObject amb = Q3AmbientLight_New( &ambient );
	Q3Group_AddObject( lights, amb );
	TQ3DirectionalLightData dir;
	dir.lightData.isOn = kQ3True;
	dir.lightData.brightness = 1.0f;
	dir.lightData.color = { 1, 1, 1 };
	dir.castsShadows = kQ3False;
	Q3Vector3D_Set( &dir.direction, -0.6f, -1.0f, -0.5f );
	TQ3LightObject dl = Q3DirectionalLight_New( &dir );
	Q3Group_AddObject( lights, dl );

	TQ3ViewObject view = Q3View_New();
	Q3View_SetDrawContext( view, dc );
	Q3View_SetRendererByType( view, kQ3RendererTypeInteractive );
	Q3View_SetCamera( view, camera );
	Q3View_SetLightGroup( view, lights );

	TQ3ShaderObject phong = Q3PhongIllumination_New();
	TQ3GeometryObject box = make_box();
	TQ3GeometryObject pyr = make_pyramid();
	TQ3Matrix4x4 m;
	Q3Matrix4x4_SetTranslate( &m, -0.55f, 0.0f, 0.0f );
	TQ3TransformObject leftT = Q3MatrixTransform_New( &m );
	TQ3Matrix4x4 r;
	Q3Matrix4x4_SetRotate_Y( &r, 0.5f );
	Q3Matrix4x4_SetTranslate( &m, 0.75f, 0.0f, 0.2f );
	Q3Matrix4x4_Multiply( &r, &m, &m );
	TQ3TransformObject rightT = Q3MatrixTransform_New( &m );

	TQ3ViewStatus status = kQ3ViewStatusError;
	for (int f = 0; f < frames; ++f)
	{
		if (Q3View_StartRendering( view ) != kQ3Success)
		{
			std::printf( "FAIL: Q3View_StartRendering\n" );
			return 20;
		}
		do
		{
			Q3Shader_Submit( phong, view );
			Q3Push_Submit( view );
			Q3Transform_Submit( leftT, view );
			Q3Geometry_Submit( box, view );
			Q3Pop_Submit( view );
			Q3Push_Submit( view );
			Q3Transform_Submit( rightT, view );
			Q3Geometry_Submit( pyr, view );
			Q3Pop_Submit( view );
			status = Q3View_EndRendering( view );
		} while (status == kQ3ViewStatusRetraverse);
	}
	std::printf( "Q3View_EndRendering: %d (0 = done)\n", (int) status );

	// PPM
	TQ3Pixmap pix = pdc.pixmap;
	if (FILE* fp = std::fopen( out, "wb" ))
	{
		std::fprintf( fp, "P6\n%u %u\n255\n", (unsigned) kW, (unsigned) kH );
		for (TQ3Uns32 y = 0; y < kH; ++y)
			for (TQ3Uns32 x = 0; x < kW; ++x)
			{
				int c[3];
				pixel_rgb( pix, x, y, c );
				std::fputc( c[0], fp ); std::fputc( c[1], fp ); std::fputc( c[2], fp );
			}
		std::fclose( fp );
		std::printf( "wrote %s\n", out );
	}

	// Checks: corner = background; box (left) reddish, pyramid (right) greenish, and shading:
	// more than a handful of distinct colours on the objects
	int fails = 0;
	int c[3];
	pixel_rgb( pix, 2, 2, c );
	std::printf( "corner   %3d %3d %3d\n", c[0], c[1], c[2] );
	if (!(c[0] < 60 && c[1] < 70 && c[2] > 70 && c[2] < 110)) { std::printf( "FAIL: background\n" ); fails++; }
	int reds = 0, greens = 0;
	std::vector<TQ3Uns32> shades;
	for (TQ3Uns32 y = 0; y < kH; ++y)
		for (TQ3Uns32 x = 0; x < kW; ++x)
		{
			pixel_rgb( pix, x, y, c );
			if (c[0] > c[1] + 40 && c[0] > c[2] + 40) reds++;
			if (c[1] > c[0] + 40 && c[1] > c[2] + 40) greens++;
			if (c[0] > c[2] + 40 || c[1] > c[2] + 40)
			{
				TQ3Uns32 v = (TQ3Uns32) c[0] << 16 | c[1] << 8 | c[2];
				bool seen = false;
				for (TQ3Uns32 s : shades) if (s == v) { seen = true; break; }
				if (!seen && shades.size() < 1000) shades.push_back( v );
			}
		}
	std::printf( "red pixels %d, green pixels %d, distinct object colours %zu\n", reds, greens, shades.size() );
	if (reds < 2000) { std::printf( "FAIL: box missing\n" ); fails++; }
	if (greens < 1000) { std::printf( "FAIL: pyramid missing\n" ); fails++; }
	if (shades.size() < 3) { std::printf( "FAIL: no shading\n" ); fails++; }
	// padding bytes between rows must be untouched
	if (image[kW * 4] != 0xCD || image[rowBytes * (kH - 1) + kW * 4 + 15] != 0xCD) { std::printf( "FAIL: row padding written\n" ); fails++; }

	Q3Object_Dispose( leftT ); Q3Object_Dispose( rightT );
	Q3Object_Dispose( box ); Q3Object_Dispose( pyr ); Q3Object_Dispose( phong );
	Q3Object_Dispose( view ); Q3Object_Dispose( lights ); Q3Object_Dispose( amb ); Q3Object_Dispose( dl );
	Q3Object_Dispose( camera ); Q3Object_Dispose( renderer ); Q3Object_Dispose( dc );
	Q3Exit();
	std::printf( "%s\n", fails ? "FAIL" : "PASS" );
	return fails ? 10 : 0;
}
