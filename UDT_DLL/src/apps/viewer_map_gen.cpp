// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 1999-2005 Id Software, Inc.
// Copyright (C) 2026 Kevin 'Kr3m' Remisoski
// Copyright (C) 2026 Gian 'myT' Schellenbaum

/*
Takes Q3/QL .bsp map files and generates map images for UDT_viewer.

For each .bsp file, we write the files viewer_data_gen and UDT_viewer need:
- $(map).png    : the top-down view of the map
- $(map).txt    : the world-space coordinates of the image's top-left and bottom-right corners, for viewer_data_gen
- $(map).mapinfo: the world-space coordinates of the image's top-left and bottom-right corners, for UDT_viewer
The map is drawn from straight above with an orthographic projection.
We only keep the surfaces facing up, so ceilings never hide the floors below them.
Floors that are above other floors are blended on top so that the lower ones stay readable.

This application is not meant to be user-facing and manual code/image touch-ups are to be expected.
A bunch of things in this are not quite how you'd want them to be.
For example, proper texture sampling would require generating mip-maps and using tri-linear filtering.
Coordinate derivatives are not used at all and we're certainly not avoiding excessive blur/aliasing.
However, you can easily hack the code to change the rescaled resolution of a given texture...
*/

#include "string.hpp"
#include "path.hpp"
#include "array.hpp"
#include "file_stream.hpp"
#include "utils.hpp"
#include "file_system.hpp"
#include "scoped_stack_allocator.hpp"
#include "stb.hpp"
#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <math.h>

static const char* SkippedShaders[] =
{
	"common/",
	"skies/",
	"sky",
	"sfx/beam",
	"flareshader",
	"noshader",
	"models/mapobjects/teleporter/energy",
	"models/mapobjects/spotlamp/spotlamp",
	"models/mapobjects/spotlamp/",
	"textures/base_trim/pewter", // cpm1a lamps
	"textures/swelt_evil8_base/e8metal03c_shiney", // cpm3a
	"textures/swelt_evil8_base/e8_base1", // cpm3a
	"textures/swelt_evil8_base/e8metal03c_shiney", // cpm3a
	"models/mapobjects/", // cpm15
	//"textures/gothic_trim/pitted_rust3_black", // cpm15
	"__trailing__"
};

static const f32 LavaColor[3] = { 1.00f, 0.43f, 0.08f };
static const f32 SlimeColor[3] = { 0.43f, 0.86f, 0.16f };
static const f32 WaterColor[3] = { 0.16f, 0.43f, 0.78f };

struct ShaderTextureOverride
{
	const char* ShaderName;
	const char* TexturePathNoExt;
};

static const ShaderTextureOverride ShaderTextureOverrides[] =
{
	{ "textures/akumacpm1a/telly", "textures/akumacpm1a/tellyfx2" },
	{ "textures/swelt_evil8_base/e8metal03c_shiney", "textures/swelt_evil8_base/e8metal03c" }, // cpm3a
	{ "__trailing__", "__example__" }
};

struct ShaderColorOverride
{
	const char* ShaderName;
	float Color[4];
};

static const ShaderColorOverride ShaderColorOverrides[] =
{
	//{ "textures/gothic_block/killtrim", { 62.0f / 255.0f, 47.0f / 255.0f, 37.0f / 255.0f, 1.0f } },
	{ "__trailing__", { 1.0f, 1.0f, 1.0f, 1.0f } }
};

static const char* ShaderWhitelist[] =
{
	"__trailing__"
};

#define BSP_LUMP_ENTITIES    0
#define BSP_LUMP_SHADERS     1
#define BSP_LUMP_VERTICES   10
#define BSP_LUMP_INDICES    11
#define BSP_LUMP_SURFACES   13
#define BSP_LUMP_LIGHTMAPS  14
#define BSP_LUMP_COUNT      17

#define BSP_LIGHTMAP_SIZE   128
#define BSP_LIGHTMAP_BYTES  (BSP_LIGHTMAP_SIZE * BSP_LIGHTMAP_SIZE * 3)

#define MST_PLANAR         1
#define MST_PATCH          2
#define MST_TRIANGLE_SOUP  3

#define PATCH_SUBDIVISIONS  4    // quads per axis for each 3x3 control point group
#define SUPER_SAMPLING      2    // we render at N times the output resolution
#define MIN_NORMAL_Z        0.2f // surfaces steeper than this are not drawn
#define CEILING_OFFSET      96.0f // how far above the highest item or spawn point we still draw, in Quake units
#define LAYER_GAP           48.0f // minimum height difference between 2 floors, in Quake units
#define LAYER_OPACITY       0.8f
#define LIQUID_OPACITY      0.6f
#define UNTEXTURED_COLOR    0.6f
#define MAX_TEXTURE_SIZE    64
#define MAX_IMAGE_SIZE      4096

enum BspSurfaceFlags : s32
{
	SURF_SKY      = 0x0004,
	SURF_NODRAW   = 0x0080,
	SURF_HINT     = 0x0100,
	SURF_SKIP     = 0x0200,
	SURF_NONSOLID = 0x4000
};

enum BspSurfaceContents : s32
{
	CONTENTS_LAVA   =  8,
	CONTENTS_SLIME  = 16,
	CONTENTS_WATER  = 32,
	CONTENTS_FOG    = 64,
	CONTENTS_LIQUID = (CONTENTS_LAVA | CONTENTS_SLIME | CONTENTS_WATER),
};

#pragma pack(push, 1)

struct BspLump
{
	s32 Offset;
	s32 Length;
};

struct BspHeader
{
	char Magic[4];
	s32 Version;
	BspLump Lumps[BSP_LUMP_COUNT];
};

struct BspShader
{
	char Name[64];
	BspSurfaceFlags SurfaceFlags;
	BspSurfaceContents ContentFlags;
};

struct BspVertex
{
	f32 Position[3];
	f32 TexCoords[2];
	f32 LightMapCoords[2];
	f32 Normal[3];
	u8 Color[4];
};

struct BspSurface
{
	s32 ShaderIndex;
	s32 FogIndex;
	s32 Type;
	s32 FirstVertex;
	s32 VertexCount;
	s32 FirstIndex;
	s32 IndexCount;
	s32 LightMapIndex;
	s32 LightMapRect[4];
	f32 LightMapVectors[12];
	s32 PatchWidth;
	s32 PatchHeight;
};

#pragma pack(pop)

struct VertexAttribute
{
	enum Id
	{
		X, Y, Z,
		S, T,
		LightMapS, LightMapT,
		NormalZ,
		R, G, B,
		Count
	};
};

struct Vertex
{
	f32 Data[VertexAttribute::Count];
};

struct Triangle
{
	Vertex Vertices[3];
	f32 Height;
	s32 ShaderIndex;
	s32 LightMapIndex;
};

struct Shader
{
	bool Whitelisted;
};

struct Texture
{
	f32 Color[4];
	f32* Pixels; // RGB, null when the image file wasn't found
	u32 Width;
	u32 Height;
	bool LoadAttempted;
	bool ConstantColor;
};

struct Pixel
{
	f32 Color[3];
	f32 Under[3]; // what was there before the top-most floor got drawn
	f32 Height;
	u8 Covered;
	u8 HasUnder;
};

struct Config
{
	udtString OutputPath;
	udtString TexturesPath;
	u32 ImageSize;
	f32 MaxHeight;
	bool MaxHeightSet;
};

static const char* TextureFileExtensions[] =
{
	"",
	".tga",
	".jpg",
	".jpeg",
	".png"
};

// the entities players can stand on or next to
static const char* GameplayEntityPrefixes[] =
{
	"info_player_",
	"weapon_",
	"ammo_",
	"item_",
	"holdable_",
	"team_CTF_"
};

static const f32* GetLiquidColor(s32 contentFlags)
{
	if(contentFlags & CONTENTS_LAVA) return LavaColor;
	if(contentFlags & CONTENTS_SLIME) return SlimeColor;
	if(contentFlags & CONTENTS_WATER) return WaterColor;
	return nullptr;
}

static int CompareTriangles(const void* aPtr, const void* bPtr)
{
	const f32 a = ((const Triangle*)aPtr)->Height;
	const f32 b = ((const Triangle*)bPtr)->Height;
	return (a > b) - (a < b);
}

// 3 passes of box blur get us close enough to a Gaussian blur
static void BlurImage(f32* image, f32* temp, u32 width, u32 height, s32 radius)
{
	const f32 scale = 1.0f / (f32)(2 * radius + 1);
	for(u32 pass = 0; pass < 3; ++pass)
	{
		for(u32 y = 0; y < height; ++y)
		{
			const f32* const src = image + y * width;
			f32* const dst = temp + y * width;
			f32 sum = 0.0f;
			for(s32 x = -radius; x <= radius; ++x)
			{
				sum += src[udt_clamp(x, 0, (s32)width - 1)];
			}
			for(s32 x = 0; x < (s32)width; ++x)
			{
				dst[x] = sum * scale;
				sum += src[udt_min(x + radius + 1, (s32)width - 1)];
				sum -= src[udt_max(x - radius, 0)];
			}
		}

		for(u32 x = 0; x < width; ++x)
		{
			f32 sum = 0.0f;
			for(s32 y = -radius; y <= radius; ++y)
			{
				sum += temp[(u32)udt_clamp(y, 0, (s32)height - 1) * width + x];
			}
			for(s32 y = 0; y < (s32)height; ++y)
			{
				image[(u32)y * width + x] = sum * scale;
				sum += temp[(u32)udt_min(y + radius + 1, (s32)height - 1) * width + x];
				sum -= temp[(u32)udt_max(y - radius, 0) * width + x];
			}
		}
	}
}

struct MapImageGenerator
{
	explicit MapImageGenerator(const Config& config)
	{
		_config = config;
	}

	bool ProcessMap(const udtString& filePath)
	{
		_tempAlloc.Clear();
		_triangles.Clear();
		_textures.Clear();

		if(udtPath::GetFileNameWithoutExtension(_mapName, _tempAlloc, filePath))
		{
			udtString::MakeLowerCase(_mapName);
		}
		else
		{
			_mapName = udtString::NewConstRef("???");
		}
		printf("Processing map %s...\n", _mapName.GetPtr());

		const bool success =
			LoadMap(filePath) &&
			ProcessWhitelist() &&
			ProcessTextureOverrides() &&
			FindMaxHeight() &&
			BuildTriangles() &&
			Render();

		printf("\n");

		for(u32 i = 0; i < _textures.GetSize(); ++i)
		{
			free(_textures[i].Pixels);
		}
		if(_fileData != nullptr)
		{
			free(_fileData);
			_fileData = nullptr;
		}
		if(_shadersEx != nullptr)
		{
			free(_shadersEx);
			_shadersEx = nullptr;
		}

		return success;
	}

private:
	template<typename T>
	bool GetLump(T*& items, u32& count, u32 lumpIndex, u32 itemSize = (u32)sizeof(T))
	{
		const BspLump& lump = ((const BspHeader*)_fileData)->Lumps[lumpIndex];
		if(lump.Offset < 0 ||
		   lump.Length < 0 ||
		   (u64)lump.Offset + (u64)lump.Length > _fileSize)
		{
			return false;
		}

		items = (T*)(_fileData + lump.Offset);
		count = (u32)lump.Length / itemSize;

		return true;
	}

	bool LoadMap(const udtString& filePath)
	{
		udtFileStream file;
		if(!file.Open(filePath.GetPtr(), udtFileOpenMode::Read))
		{
			fprintf(stderr, "ERROR: Failed to open '%s'\n", filePath.GetPtr());
			return false;
		}

		_fileSize = (u64)file.Length();
		if(_fileSize < sizeof(BspHeader) || _fileSize > (u64)UDT_S32_MAX)
		{
			fprintf(stderr, "ERROR: Invalid file size: '%s'\n", filePath.GetPtr());
			return false;
		}

		_fileData = (u8*)malloc((size_t)_fileSize);
		if(_fileData == nullptr ||
		   file.Read(_fileData, (u32)_fileSize, 1) != 1)
		{
			fprintf(stderr, "ERROR: Failed to read '%s'\n", filePath.GetPtr());
			return false;
		}

		// Quake 3 is version 46 and Quake Live is version 47 but the lumps we read are the same.
		const BspHeader* const header = (const BspHeader*)_fileData;
		if(memcmp(header->Magic, "IBSP", 4) != 0 ||
		   (header->Version != 46 && header->Version != 47))
		{
			fprintf(stderr, "ERROR: Not a Q3/QL map: '%s'\n", filePath.GetPtr());
			return false;
		}

		if(!GetLump(_entities, _entitiesLength, BSP_LUMP_ENTITIES) ||
		   !GetLump(_shaders, _shaderCount, BSP_LUMP_SHADERS) ||
		   !GetLump(_vertices, _vertexCount, BSP_LUMP_VERTICES) ||
		   !GetLump(_indices, _indexCount, BSP_LUMP_INDICES) ||
		   !GetLump(_surfaces, _surfaceCount, BSP_LUMP_SURFACES) ||
		   !GetLump(_lightMaps, _lightMapCount, BSP_LUMP_LIGHTMAPS, BSP_LIGHTMAP_BYTES))
		{
			fprintf(stderr, "ERROR: Invalid lump: '%s'\n", filePath.GetPtr());
			return false;
		}

		return true;
	}

	bool ProcessTextureOverrides()
	{
		for(u32 o = 0; o < UDT_COUNT_OF(ShaderTextureOverrides); ++o)
		{
			const ShaderTextureOverride sto = ShaderTextureOverrides[o];
			for(u32 s = 0; s < _shaderCount; ++s)
			{
				BspShader& shader = _shaders[s];
				if(strcmp(shader.Name, sto.ShaderName) == 0)
				{
					strcpy(shader.Name, sto.TexturePathNoExt);
					_shadersEx[s].Whitelisted = true;
					break;
				}
			}
		}

		return true;
	}

	bool ProcessWhitelist()
	{
		_shadersEx = (Shader*)calloc(_shaderCount, sizeof(Shader));
		if(_shadersEx == nullptr)
		{
			return false;
		}

		for(u32 w = 0; w < UDT_COUNT_OF(ShaderWhitelist); ++w)
		{
			const char* const shaderName = ShaderWhitelist[w];
			for(u32 s = 0; s < _shaderCount; ++s)
			{
				const BspShader& shader = _shaders[s];
				if(strcmp(shader.Name, shaderName) == 0)
				{
					_shadersEx[s].Whitelisted = true;
					break;
				}
			}
		}

		return true;
	}

	// The top faces of whatever is above the playable area (beams, roofs, light fixtures, etc) would hide the floors.
	// The items and spawn points tell us how high up players can be, so we ignore everything that's too far above them.
	bool FindMaxHeight()
	{
		_maxHeight = 1000000.0f;
		if(_config.MaxHeightSet)
		{
			_maxHeight = _config.MaxHeight;
			return true;
		}

		bool found = false;
		f32 maxHeight = -1000000.0f;
		const char* c = _entities;
		const char* const end = _entities + _entitiesLength;
		while(c < end)
		{
			// one entity: { "key" "value" ... }
			while(c < end && *c != '{') ++c;
			bool gameplayEntity = false;
			bool hasOrigin = false;
			f32 origin[3] = { 0.0f, 0.0f, 0.0f };
			while(c < end && *c != '}')
			{
				char strings[2][64];
				u32 stringCount = 0;
				while(c < end && *c != '}' && stringCount < 2)
				{
					if(*c++ != '"')
					{
						continue;
					}
					u32 length = 0;
					while(c < end && *c != '"')
					{
						if(length < sizeof(strings[0]) - 1)
						{
							strings[stringCount][length++] = *c;
						}
						++c;
					}
					strings[stringCount++][length] = '\0';
					++c;
				}
				if(stringCount < 2)
				{
					break;
				}

				if(strcmp(strings[0], "classname") == 0)
				{
					for(u32 i = 0; i < UDT_COUNT_OF(GameplayEntityPrefixes); ++i)
					{
						if(udtString::StartsWithNoCase(udtString::NewConstRef(strings[1]), GameplayEntityPrefixes[i]))
						{
							gameplayEntity = true;
							break;
						}
					}
				}
				else if(strcmp(strings[0], "origin") == 0)
				{
					hasOrigin = sscanf(strings[1], "%f %f %f", &origin[0], &origin[1], &origin[2]) == 3;
				}
			}

			if(gameplayEntity && hasOrigin)
			{
				maxHeight = udt_max(maxHeight, origin[2]);
				found = true;
			}
		}

		if(found)
		{
			_maxHeight = maxHeight + CEILING_OFFSET;
		}

		return true;
	}

	bool IsShaderWhitelisted(s32 shaderIndex)
	{
		return _shadersEx[shaderIndex].Whitelisted;
	}

	bool IsShaderDrawn(const BspShader& shader)
	{
		if(shader.SurfaceFlags & (SURF_SKY | SURF_NODRAW | SURF_HINT | SURF_SKIP))
		{
			return false;
		}

		if(shader.ContentFlags & CONTENTS_FOG)
		{
			return false;
		}

		// decals, flames, light beams, etc
		if((shader.SurfaceFlags & SURF_NONSOLID) != 0 &&
		   (shader.ContentFlags & CONTENTS_LIQUID) == 0)
		{
			return false;
		}

		char nameBuffer[sizeof(shader.Name) + 1];
		memcpy(nameBuffer, shader.Name, sizeof(shader.Name));
		nameBuffer[sizeof(shader.Name)] = '\0';
		const udtString name = udtString::NewConstRef(nameBuffer);
		for(u32 i = 0; i < UDT_COUNT_OF(SkippedShaders); ++i)
		{
			if(udtString::ContainsNoCase(name, SkippedShaders[i]))
			{
				return false;
			}
		}

		return true;
	}

	static void ConvertVertex(Vertex& out, const BspVertex& in)
	{
		// The file's data isn't guaranteed to be aligned.
		BspVertex v;
		memcpy(&v, &in, sizeof(v));
		out.Data[VertexAttribute::X] = v.Position[0];
		out.Data[VertexAttribute::Y] = v.Position[1];
		out.Data[VertexAttribute::Z] = v.Position[2];
		out.Data[VertexAttribute::S] = v.TexCoords[0];
		out.Data[VertexAttribute::T] = v.TexCoords[1];
		out.Data[VertexAttribute::LightMapS] = v.LightMapCoords[0];
		out.Data[VertexAttribute::LightMapT] = v.LightMapCoords[1];
		out.Data[VertexAttribute::NormalZ] = v.Normal[2];
		out.Data[VertexAttribute::R] = (f32)v.Color[0] / 255.0f;
		out.Data[VertexAttribute::G] = (f32)v.Color[1] / 255.0f;
		out.Data[VertexAttribute::B] = (f32)v.Color[2] / 255.0f;
	}

	void AddTriangle(const Vertex& v0, const Vertex& v1, const Vertex& v2, const BspSurface& surface)
	{
		const f32 normalZ =
			v0.Data[VertexAttribute::NormalZ] +
			v1.Data[VertexAttribute::NormalZ] +
			v2.Data[VertexAttribute::NormalZ];
		if(normalZ < 3.0f * MIN_NORMAL_Z)
		{
			return;
		}

		Triangle triangle;
		triangle.Vertices[0] = v0;
		triangle.Vertices[1] = v1;
		triangle.Vertices[2] = v2;
		triangle.ShaderIndex = surface.ShaderIndex;
		triangle.LightMapIndex = surface.LightMapIndex;
		triangle.Height = 0.0f;
		for(u32 v = 0; v < 3; ++v)
		{
			const f32* const data = triangle.Vertices[v].Data;
			for(u32 i = 0; i < 3; ++i)
			{
				if(!(fabsf(data[i]) < 1000000.0f))
				{
					return;
				}
			}
			triangle.Height += data[VertexAttribute::Z] / 3.0f;
		}

		if(triangle.Height > _maxHeight)
		{
			return;
		}

		if(udtString::Equals(_mapName, "cpm15"))
		{
			// Scale texture coordinates.
			if(strcmp(_shaders[surface.ShaderIndex].Name, "textures/gothic_block/killtrim") == 0)
			{
				for(u32 i = 0; i < 3; ++i)
				{
					Vertex& v = triangle.Vertices[i];
					v.Data[VertexAttribute::S] *= 0.25f;
					v.Data[VertexAttribute::T] *= 0.25f;
				}
			}
		}
		else if(udtString::Equals(_mapName, "eizdm4-b15"))
		{
			// Scale texture coordinates.
			if(strcmp(_shaders[surface.ShaderIndex].Name, "textures/nodm18/mrcfloor03_green") == 0)
			{
				for(u32 i = 0; i < 3; ++i)
				{
					Vertex& v = triangle.Vertices[i];
					v.Data[VertexAttribute::S] *= 0.5f;
					v.Data[VertexAttribute::T] *= 0.5f;
				}
			}
		}

		for(u32 v = 0; v < 3; ++v)
		{
			const f32* const data = triangle.Vertices[v].Data;
			for(u32 i = 0; i < 3; ++i)
			{
				_min[i] = udt_min(_min[i], data[i]);
				_max[i] = udt_max(_max[i], data[i]);
			}
		}
		_triangles.Add(triangle);
	}

	void AddPatch(const BspSurface& surface)
	{
		const s32 width = surface.PatchWidth;
		const s32 height = surface.PatchHeight;
		if(width < 3 || height < 3 ||
		   (s64)width * (s64)height > (s64)surface.VertexCount)
		{
			return;
		}

		const u32 gridSize = PATCH_SUBDIVISIONS + 1;
		Vertex grid[gridSize * gridSize];
		Vertex controlPoints[9];
		for(s32 py = 0; py + 2 < height; py += 2)
		{
			for(s32 px = 0; px + 2 < width; px += 2)
			{
				for(s32 i = 0; i < 9; ++i)
				{
					const s32 index = surface.FirstVertex + (py + i / 3) * width + px + (i % 3);
					ConvertVertex(controlPoints[i], _vertices[index]);
				}

				for(u32 gy = 0; gy < gridSize; ++gy)
				{
					const f32 t = (f32)gy / (f32)PATCH_SUBDIVISIONS;
					const f32 bt[3] = { (1.0f - t) * (1.0f - t), 2.0f * t * (1.0f - t), t * t };
					for(u32 gx = 0; gx < gridSize; ++gx)
					{
						const f32 s = (f32)gx / (f32)PATCH_SUBDIVISIONS;
						const f32 bs[3] = { (1.0f - s) * (1.0f - s), 2.0f * s * (1.0f - s), s * s };
						Vertex& vertex = grid[gy * gridSize + gx];
						for(u32 a = 0; a < (u32)VertexAttribute::Count; ++a)
						{
							f32 value = 0.0f;
							for(u32 i = 0; i < 9; ++i)
							{
								value += controlPoints[i].Data[a] * bt[i / 3] * bs[i % 3];
							}
							vertex.Data[a] = value;
						}
					}
				}

				for(u32 gy = 0; gy < PATCH_SUBDIVISIONS; ++gy)
				{
					for(u32 gx = 0; gx < PATCH_SUBDIVISIONS; ++gx)
					{
						const Vertex& v0 = grid[gy * gridSize + gx];
						const Vertex& v1 = grid[gy * gridSize + gx + 1];
						const Vertex& v2 = grid[(gy + 1) * gridSize + gx];
						const Vertex& v3 = grid[(gy + 1) * gridSize + gx + 1];
						AddTriangle(v0, v1, v3, surface);
						AddTriangle(v0, v3, v2, surface);
					}
				}
			}
		}
	}

	bool BuildTriangles()
	{
		for(u32 i = 0; i < 3; ++i)
		{
			_min[i] = 1000000.0f;
			_max[i] = -1000000.0f;
		}

		for(u32 s = 0; s < _surfaceCount; ++s)
		{
			const BspSurface& surface = _surfaces[s];
			if(surface.ShaderIndex < 0 ||
			   (u32)surface.ShaderIndex >= _shaderCount ||
			   surface.FirstVertex < 0 ||
			   surface.VertexCount < 0 ||
			   (u64)surface.FirstVertex + (u64)surface.VertexCount > (u64)_vertexCount)
			{
				continue;
			}

			const BspShader& shader = _shaders[surface.ShaderIndex];
			if(!IsShaderWhitelisted(surface.ShaderIndex) && !IsShaderDrawn(shader))
			{
				continue;
			}

			if(surface.Type == MST_PATCH)
			{
				AddPatch(surface);
			}
			else if(surface.Type == MST_PLANAR || surface.Type == MST_TRIANGLE_SOUP)
			{
				if(surface.FirstIndex < 0 ||
				   surface.IndexCount < 0 ||
				   (u64)surface.FirstIndex + (u64)surface.IndexCount > (u64)_indexCount)
				{
					continue;
				}

				for(s32 i = 0; i + 2 < surface.IndexCount; i += 3)
				{
					Vertex vertices[3];
					bool valid = true;
					for(s32 v = 0; v < 3; ++v)
					{
						const s32 index = _indices[surface.FirstIndex + i + v];
						if(index < 0 || index >= surface.VertexCount)
						{
							valid = false;
							break;
						}
						ConvertVertex(vertices[v], _vertices[surface.FirstVertex + index]);
					}
					if(valid)
					{
						AddTriangle(vertices[0], vertices[1], vertices[2], surface);
					}
				}
			}
		}

		if(_triangles.GetSize() == 0)
		{
			fprintf(stderr, "ERROR: No floor surface found\n");
			return false;
		}

		// We draw from the bottom up.
		qsort(_triangles.GetStartAddress(), (size_t)_triangles.GetSize(), sizeof(Triangle), &CompareTriangles);

#if 0
		// force cpm3a bounding box
		_min[0] = -656.0f;
		_min[1] = -960.0f;
		_min[2] = -512.0f;
		_max[0] = 1320.0f;
		_max[1] =  608.0f;
		_max[2] =   64.0f;
#endif

		return true;
	}

	void LoadTexture(Texture& texture, const BspShader& shader, s32 shaderIndex)
	{
		texture.LoadAttempted = true;
		texture.ConstantColor = false;
		texture.Pixels = nullptr;
		texture.Width = 0;
		texture.Height = 0;
		for(u32 o = 0; o < UDT_COUNT_OF(ShaderColorOverrides); ++o)
		{
			const ShaderColorOverride& sco = ShaderColorOverrides[o];
			if(strcmp(shader.Name, sco.ShaderName) == 0)
			{
				texture.ConstantColor = true;
				memcpy(texture.Color, sco.Color, sizeof(texture.Color));
				_shadersEx[shaderIndex].Whitelisted = true;
				break;
			}
		}
		if(texture.ConstantColor)
		{
			printf("Texture: %-65s replaced with color %g %g %g\n",
				shader.Name, texture.Color[0], texture.Color[1], texture.Color[2]);
			return;
		}

		if(udtString::IsNullOrEmpty(_config.TexturesPath))
		{
			fprintf(stderr, "Texture: %-65s not loaded due to invalid/missing texture path\n", shader.Name);
			return;
		}

		udtVMScopedStackAllocator allocScope(_tempAlloc);

		// A lot of shaders have the name of their main texture.
		// For those that don't, we would have to read the shader scripts so we just use a flat color instead.
		udtString name = udtString::NewClone(_tempAlloc, shader.Name);
		int width = 0;
		int height = 0;
		int channels = 0;
		stbi_uc* pixels = nullptr;
		for(u32 pass = 0; pass < 2 && pixels == nullptr; ++pass)
		{
			udtString filePathNoExt;
			udtPath::Combine(filePathNoExt, _tempAlloc, _config.TexturesPath, name);
			for(u32 i = 0; i < UDT_COUNT_OF(TextureFileExtensions) && pixels == nullptr; ++i)
			{
				const udtString filePath = udtString::NewFromConcatenating(_tempAlloc, filePathNoExt, udtString::NewConstRef(TextureFileExtensions[i]));
				if(udtFileStream::Exists(filePath.GetPtr()))
				{
					pixels = stbi_load(filePath.GetPtr(), &width, &height, &channels, 3);
				}
			}
			udtString::MakeLowerCase(name);
		}

		if(pixels == nullptr || width <= 0 || height <= 0)
		{
			if(pixels != nullptr)
			{
				stbi_image_free(pixels);
			}
			fprintf(stderr, "Texture: %-65s failed to find/load\n", shader.Name);
			return;
		}

		// The textures are much smaller on the image than they are in the game,
		// so we shrink them to avoid ending up with noise.
		u32 step = 1;
		while((u32)width / step > MAX_TEXTURE_SIZE || (u32)height / step > MAX_TEXTURE_SIZE)
		{
			step *= 2;
		}

		const u32 w = udt_max((u32)width / step, (u32)1);
		const u32 h = udt_max((u32)height / step, (u32)1);
		const u32 stepX = udt_max((u32)width / w, (u32)1);
		const u32 stepY = udt_max((u32)height / h, (u32)1);
		f32* const floatPixels = (f32*)malloc((size_t)w * (size_t)h * 3 * sizeof(f32));
		if(floatPixels != nullptr)
		{
			const f32 scale = 1.0f / (255.0f * (f32)(stepX * stepY));
			for(u32 y = 0; y < h; ++y)
			{
				for(u32 x = 0; x < w; ++x)
				{
					u32 sum[3] = { 0, 0, 0 };
					for(u32 sy = 0; sy < stepY; ++sy)
					{
						const stbi_uc* in = pixels + ((y * stepY + sy) * (u32)width + x * stepX) * 3;
						for(u32 sx = 0; sx < stepX; ++sx)
						{
							sum[0] += in[0];
							sum[1] += in[1];
							sum[2] += in[2];
							in += 3;
						}
					}
					f32* const out = floatPixels + (y * w + x) * 3;
					out[0] = (f32)sum[0] * scale;
					out[1] = (f32)sum[1] * scale;
					out[2] = (f32)sum[2] * scale;
				}
			}
			texture.Pixels = floatPixels;
			texture.Width = w;
			texture.Height = h;

			printf("Texture: %-65s loaded\n", shader.Name);
		}
		else
		{
			fprintf(stderr, "Texture: %-65s failed allocate memory\n", shader.Name);
		}

		stbi_image_free(pixels);
	}

	void SampleLightMap(f32* result, u32 lightMapIndex, f32 s, f32 t)
	{
		const u8* const lightMap = _lightMaps + (size_t)lightMapIndex * BSP_LIGHTMAP_BYTES;
		const f32 x = udt_clamp(s * (f32)BSP_LIGHTMAP_SIZE - 0.5f, 0.0f, (f32)(BSP_LIGHTMAP_SIZE - 1));
		const f32 y = udt_clamp(t * (f32)BSP_LIGHTMAP_SIZE - 0.5f, 0.0f, (f32)(BSP_LIGHTMAP_SIZE - 1));
		const u32 x0 = (u32)x;
		const u32 y0 = (u32)y;
		const u32 x1 = udt_min(x0 + 1, (u32)BSP_LIGHTMAP_SIZE - 1);
		const u32 y1 = udt_min(y0 + 1, (u32)BSP_LIGHTMAP_SIZE - 1);
		const f32 fx = x - (f32)x0;
		const f32 fy = y - (f32)y0;
		const u8* const p00 = lightMap + (y0 * BSP_LIGHTMAP_SIZE + x0) * 3;
		const u8* const p10 = lightMap + (y0 * BSP_LIGHTMAP_SIZE + x1) * 3;
		const u8* const p01 = lightMap + (y1 * BSP_LIGHTMAP_SIZE + x0) * 3;
		const u8* const p11 = lightMap + (y1 * BSP_LIGHTMAP_SIZE + x1) * 3;
		for(u32 i = 0; i < 3; ++i)
		{
			const f32 top = (f32)p00[i] + ((f32)p10[i] - (f32)p00[i]) * fx;
			const f32 bottom = (f32)p01[i] + ((f32)p11[i] - (f32)p01[i]) * fx;
			result[i] = (top + (bottom - top) * fy) / 255.0f;
		}
	}

	void DrawTriangle(const Triangle& triangle, Pixel* pixels, u32 width, u32 height, f32 scale)
	{
		f32 x[3];
		f32 y[3];
		for(u32 i = 0; i < 3; ++i)
		{
			x[i] = (triangle.Vertices[i].Data[VertexAttribute::X] - _imageMin[0]) * scale;
			y[i] = (_imageMax[1] - triangle.Vertices[i].Data[VertexAttribute::Y]) * scale;
		}

		const f32 denominator = (y[1] - y[2]) * (x[0] - x[2]) + (x[2] - x[1]) * (y[0] - y[2]);
		if(fabsf(denominator) < 0.000001f)
		{
			return;
		}

		const BspShader shader = _shaders[triangle.ShaderIndex];
		const f32* const liquidColor = GetLiquidColor(shader.ContentFlags);
		Texture& texture = _textures[(u32)triangle.ShaderIndex];
		if(!texture.LoadAttempted && liquidColor == nullptr)
		{
			LoadTexture(texture, shader, triangle.ShaderIndex);
		}

		const s32 x0 = udt_max((s32)floorf(udt_min(x[0], udt_min(x[1], x[2]))), (s32)0);
		const s32 y0 = udt_max((s32)floorf(udt_min(y[0], udt_min(y[1], y[2]))), (s32)0);
		const s32 x1 = udt_min((s32)ceilf(udt_max(x[0], udt_max(x[1], x[2]))), (s32)width - 1);
		const s32 y1 = udt_min((s32)ceilf(udt_max(y[0], udt_max(y[1], y[2]))), (s32)height - 1);
		const bool lightMapped = triangle.LightMapIndex >= 0 && (u32)triangle.LightMapIndex < _lightMapCount;
		const f32 epsilon = -0.0005f;
		for(s32 py = y0; py <= y1; ++py)
		{
			const f32 fy = (f32)py + 0.5f;
			for(s32 px = x0; px <= x1; ++px)
			{
				const f32 fx = (f32)px + 0.5f;
				f32 w[3];
				w[0] = ((y[1] - y[2]) * (fx - x[2]) + (x[2] - x[1]) * (fy - y[2])) / denominator;
				w[1] = ((y[2] - y[0]) * (fx - x[2]) + (x[0] - x[2]) * (fy - y[2])) / denominator;
				w[2] = 1.0f - w[0] - w[1];
				if(w[0] < epsilon || w[1] < epsilon || w[2] < epsilon)
				{
					continue;
				}

				f32 a[VertexAttribute::Count];
				for(u32 i = 0; i < (u32)VertexAttribute::Count; ++i)
				{
					a[i] =
						w[0] * triangle.Vertices[0].Data[i] +
						w[1] * triangle.Vertices[1].Data[i] +
						w[2] * triangle.Vertices[2].Data[i];
				}

				f32 color[3];
				if(liquidColor != nullptr)
				{
					color[0] = liquidColor[0];
					color[1] = liquidColor[1];
					color[2] = liquidColor[2];
				}
				else
				{
					if(texture.Pixels != nullptr)
					{
						const f32 s = a[VertexAttribute::S] - floorf(a[VertexAttribute::S]);
						const f32 t = a[VertexAttribute::T] - floorf(a[VertexAttribute::T]);
						const u32 tx = udt_min((u32)(s * (f32)texture.Width), texture.Width - 1);
						const u32 ty = udt_min((u32)(t * (f32)texture.Height), texture.Height - 1);
						const f32* const texel = texture.Pixels + (ty * texture.Width + tx) * 3;
						color[0] = texel[0];
						color[1] = texel[1];
						color[2] = texel[2];
					}
					else if(texture.ConstantColor)
					{
						color[0] = texture.Color[0];
						color[1] = texture.Color[1];
						color[2] = texture.Color[2];
					}
					else
					{
						color[0] = UNTEXTURED_COLOR;
						color[1] = UNTEXTURED_COLOR;
						color[2] = UNTEXTURED_COLOR;
					}

					// The factor of 2 is the engine's overbright.
					f32 light[3];
					if(lightMapped)
					{
						SampleLightMap(light, (u32)triangle.LightMapIndex, a[VertexAttribute::LightMapS], a[VertexAttribute::LightMapT]);
						if(udtString::Equals(_mapName, "cpm3a"))
						{
							// Compress the range towards the top for ugly lightmaps.
							for(u32 i = 0; i < 3; ++i)
							{
								float v = 0.6f + light[i] * 0.4f;
								light[i] = udt_clamp(1.0f * v * v, 0.0f, 1.6f);
							}
						}
						else
						{
							// Default behavior.
							for(u32 i = 0; i < 3; ++i)
							{
								light[i] = udt_clamp(light[i] * 2.0f, 0.0f, 1.6f);
							}
						}
					}
					else
					{
						for(u32 i = 0; i < 3; ++i)
						{
							light[i] = udt_clamp(a[VertexAttribute::R + i] * 2.0f, 0.35f, 1.6f);
						}
					}

					for(u32 i = 0; i < 3; ++i)
					{
						color[i] = udt_min(color[i] * light[i], 1.0f);
					}
				}

				Pixel& pixel = pixels[(u32)py * width + (u32)px];
				const f32 z = a[VertexAttribute::Z];

				if(udtString::Equals(_mapName, "cpm15"))
				{
					if(strcmp(shader.Name, "textures/blemish/mb06_atech2_c") == 0 ||
						strcmp(shader.Name, "textures/gothic_floor/metalbridge06") == 0 ||
						strcmp(shader.Name, "textures/gothic_trim/baseboard01") == 0)
					{
						pixel.Covered = 1;
						pixel.HasUnder = 0;
						pixel.Height = z;
						memcpy(pixel.Color, color, sizeof(color));
						continue;
					}
				}

				if(!pixel.Covered)
				{
					pixel.Covered = 1;
					pixel.HasUnder = 0;
					pixel.Height = z;
					memcpy(pixel.Color, color, sizeof(color));
					continue;
				}

				if(z < pixel.Height - LAYER_GAP)
				{
					// hidden by a floor above
					continue;
				}

				f32 opacity = LAYER_OPACITY;
				if(liquidColor != nullptr)
				{
					memcpy(pixel.Under, pixel.Color, sizeof(pixel.Under));
					pixel.HasUnder = 1;
					opacity = LIQUID_OPACITY;
				}
				else if(z > pixel.Height + LAYER_GAP)
				{
					memcpy(pixel.Under, pixel.Color, sizeof(pixel.Under));
					pixel.HasUnder = 1;
				}

				pixel.Height = udt_max(pixel.Height, z);
				if(pixel.HasUnder)
				{
					for(u32 i = 0; i < 3; ++i)
					{
						pixel.Color[i] = pixel.Under[i] + (color[i] - pixel.Under[i]) * opacity;
					}
				}
				else
				{
					memcpy(pixel.Color, color, sizeof(color));
				}
			}
		}
	}

	// A lot of maps have dark light maps and rely on the engine's gamma/overbright settings,
	// so we raise the brightness when needed to keep the floors readable.
	static void FixExposure(Pixel* pixels, u32 pixelCount)
	{
		f64 sum = 0.0;
		u32 count = 0;
		for(u32 i = 0; i < pixelCount; ++i)
		{
			const Pixel& pixel = pixels[i];
			if(pixel.Covered)
			{
				sum += 0.3 * (f64)pixel.Color[0] + 0.59 * (f64)pixel.Color[1] + 0.11 * (f64)pixel.Color[2];
				++count;
			}
		}

		if(count == 0)
		{
			return;
		}

		const f32 targetLuminance = 0.4f;
		const f32 maxGain = 2.6f;
		const f32 luminance = (f32)(sum / (f64)count);
		const f32 gain = udt_clamp(targetLuminance / udt_max(luminance, 0.004f), 1.0f, maxGain);
		if(gain < 1.05f)
		{
			return;
		}

		for(u32 i = 0; i < pixelCount; ++i)
		{
			Pixel& pixel = pixels[i];
			pixel.Color[0] = udt_min(pixel.Color[0] * gain, 1.0f);
			pixel.Color[1] = udt_min(pixel.Color[1] * gain, 1.0f);
			pixel.Color[2] = udt_min(pixel.Color[2] * gain, 1.0f);
		}
	}

	bool Render()
	{
		// The margin leaves enough room for the map's shadow.
		const u32 maxSize = _config.ImageSize;
		const s32 blurRadius = (s32)udt_max(maxSize / 100, (u32)2);
		const u32 margin = (u32)blurRadius * 4;
		const f32 mapWidth = _max[0] - _min[0];
		const f32 mapHeight = _max[1] - _min[1];
		if(mapWidth < 1.0f || mapHeight < 1.0f || maxSize <= 4 * margin)
		{
			fprintf(stderr, "ERROR: Invalid map or image size\n");
			return false;
		}

		// The viewer computes a single scale from the image's size and the coordinates in the text file.
		// Therefore, the coordinates we write must be those of the image's edges.
		const f32 scale = (f32)(maxSize - 2 * margin) / udt_max(mapWidth, mapHeight);
		const u32 width = (u32)ceilf(mapWidth * scale - 0.01f) + 2 * margin;
		const u32 height = (u32)ceilf(mapHeight * scale - 0.01f) + 2 * margin;
		_imageMin[0] = _min[0] - (f32)margin / scale;
		_imageMax[1] = _max[1] + (f32)margin / scale;
		_imageMax[0] = _imageMin[0] + (f32)width / scale;
		_imageMin[1] = _imageMax[1] - (f32)height / scale;

		const u32 renderWidth = width * SUPER_SAMPLING;
		const u32 renderHeight = height * SUPER_SAMPLING;
		const size_t pixelCount = (size_t)width * (size_t)height;
		Pixel* const pixels = (Pixel*)calloc((size_t)renderWidth * (size_t)renderHeight, sizeof(Pixel));
		f32* const coverage = (f32*)malloc(pixelCount * 3 * sizeof(f32));
		f32* const colors = (f32*)malloc(pixelCount * 3 * sizeof(f32));
		u8* const output = (u8*)malloc(pixelCount * 3);
		bool success = false;
		if(pixels != nullptr &&
			coverage != nullptr &&
			colors != nullptr &&
			output != nullptr)
		{
			_textures.Resize(_shaderCount);
			memset(_textures.GetStartAddress(), 0, _shaderCount * decltype(_textures)::TypeSize);

			for(u32 i = 0, count = _triangles.GetSize(); i < count; ++i)
			{
				DrawTriangle(_triangles[i], pixels, renderWidth, renderHeight, scale * (f32)SUPER_SAMPLING);
			}
			FixExposure(pixels, renderWidth * renderHeight);

			// down-sample
			const f32 sampleScale = 1.0f / (f32)(SUPER_SAMPLING * SUPER_SAMPLING);
			for(u32 y = 0; y < height; ++y)
			{
				for(u32 x = 0; x < width; ++x)
				{
					f32 color[3] = { 0.0f, 0.0f, 0.0f };
					f32 covered = 0.0f;
					for(u32 sy = 0; sy < SUPER_SAMPLING; ++sy)
					{
						for(u32 sx = 0; sx < SUPER_SAMPLING; ++sx)
						{
							const Pixel& pixel = pixels[(y * SUPER_SAMPLING + sy) * renderWidth + x * SUPER_SAMPLING + sx];
							if(pixel.Covered)
							{
								color[0] += pixel.Color[0];
								color[1] += pixel.Color[1];
								color[2] += pixel.Color[2];
								covered += 1.0f;
							}
						}
					}
					const size_t index = (size_t)y * width + x;
					colors[index * 3 + 0] = color[0] * sampleScale;
					colors[index * 3 + 1] = color[1] * sampleScale;
					colors[index * 3 + 2] = color[2] * sampleScale;
					coverage[index] = covered * sampleScale;
					coverage[pixelCount + index] = covered * sampleScale;
				}
			}

			// white background with the map's shadow, like the hand-made images
			f32* const shadow = coverage + pixelCount;
			BlurImage(shadow, coverage + 2 * pixelCount, width, height, blurRadius);
			for(size_t i = 0; i < pixelCount; ++i)
			{
				const f32 background = (1.0f - 0.6f * shadow[i]) * (1.0f - coverage[i]);
				for(u32 c = 0; c < 3; ++c)
				{
					const f32 value = colors[i * 3 + c] + background;
					output[i * 3 + c] = (u8)(udt_clamp(value, 0.0f, 1.0f) * 255.0f + 0.5f);
				}
			}

			success = WriteFiles(output, width, height);
		}
		else
		{
			fprintf(stderr, "ERROR: Failed to allocate memory for a %dx%d image\n", (int)width, (int)height);
		}

		if(pixels != nullptr)
		{
			free(pixels);
		}
		if(coverage != nullptr)
		{
			free(coverage);
		}
		if(colors != nullptr)
		{
			free(colors);
		}
		if(output != nullptr)
		{
			free(output);
		}

		return success;
	}

	bool WriteFiles(const u8* pixels, u32 width, u32 height)
	{
		{
			udtString imageFilePath;
			const udtString imageFileName = udtString::NewFromConcatenating(_tempAlloc, _mapName, udtString::NewConstRef(".png"));
			udtPath::Combine(imageFilePath, _tempAlloc, _config.OutputPath, imageFileName);
			if(!stbi_write_png(imageFilePath.GetPtr(), (int)width, (int)height, 3, pixels, (int)width * 3))
			{
				fprintf(stderr, "ERROR: Failed to write file '%s'\n", imageFilePath.GetPtr());
				return false;
			}
			printf("Wrote '%s'\n", imageFilePath.GetPtr());
		}

		// Same layout as the existing files: top-left corner first, then bottom-right corner.
		f32 min[3];
		f32 max[3];
		min[0] = _imageMin[0];
		min[1] = _imageMax[1];
		min[2] = _min[2];
		max[0] = _imageMax[0];
		max[1] = _imageMin[1];
		max[2] = _max[2];

		{
			udtString textFilePath;
			const udtString textFileName = udtString::NewFromConcatenating(_tempAlloc, _mapName, udtString::NewConstRef(".txt"));
			udtPath::Combine(textFilePath, _tempAlloc, _config.OutputPath, textFileName);

			char text[256];
			const int length = sprintf(text, "origin = %.2f %.2f %.2f\r\nend = %.2f %.2f %.2f",
				min[0], min[1], min[2], max[0], max[1], max[2]);

			udtFileStream textFile;
			if(length <= 0 ||
				!textFile.Open(textFilePath.GetPtr(), udtFileOpenMode::Write) ||
				textFile.Write(text, (u32)length, 1) != 1)
			{
				fprintf(stderr, "ERROR: Failed to write file '%s'\n", textFilePath.GetPtr());
				return false;
			}
			printf("Wrote '%s'\n", textFilePath.GetPtr());
		}

		{
			udtString infoFilePath;
			const udtString infoFileName = udtString::NewFromConcatenating(_tempAlloc, _mapName, udtString::NewConstRef(".mapinfo"));
			udtPath::Combine(infoFilePath, _tempAlloc, _config.OutputPath, infoFileName);

			f32 realMin[3];
			f32 realMax[3];
			for(u32 i = 0; i < 3; ++i)
			{
				realMin[i] = udt_min(min[i], max[i]);
				realMax[i] = udt_max(min[i], max[i]);
			}

			const u32 version = 1;
			udtFileStream infoFile;
			if(!infoFile.Open(infoFilePath.GetPtr(), udtFileOpenMode::Write) ||
				!infoFile.Write(&version, 4, 1) ||
				!infoFile.Write(realMin, 12, 1) ||
				!infoFile.Write(realMax, 12, 1))
			{
				fprintf(stderr, "ERROR: Failed to write file '%s'\n", infoFilePath.GetPtr());
				return false;
			}
			printf("Wrote '%s'\n", infoFilePath.GetPtr());
		}

		return true;
	}

	udtVMArray<Triangle> _triangles { "MapImageGenerator::TrianglesArray" };
	udtVMArray<Texture> _textures { "MapImageGenerator::TexturesArray" };
	udtVMLinearAllocator _tempAlloc { "MapImageGenerator::Temp" };
	Config _config;
	udtString _mapName;
	u8* _fileData = nullptr;
	u64 _fileSize = 0;
	const char* _entities = nullptr;
	BspShader* _shaders = nullptr;
	Shader* _shadersEx = nullptr;
	const BspVertex* _vertices = nullptr;
	const s32* _indices = nullptr;
	const BspSurface* _surfaces = nullptr;
	const u8* _lightMaps = nullptr;
	u32 _entitiesLength = 0;
	u32 _shaderCount = 0;
	u32 _vertexCount = 0;
	u32 _indexCount = 0;
	u32 _surfaceCount = 0;
	u32 _lightMapCount = 0;
	f32 _maxHeight = 0.0f; // surfaces above this are not drawn
	f32 _min[3]; // bounding box of the surfaces we draw
	f32 _max[3];
	f32 _imageMin[2]; // world-space coordinates of the image's edges
	f32 _imageMax[2];
};

void PrintHelp()
{
	printf("Generates the 2D viewer's map images and coordinates files from compiled maps.\n");
	printf("\n");
	printf("viewer_map_gen [-o=outputfolder] [-t=texturesfolder] [-s=size] [-z=height] inputpath\n");
	printf("\n");
	printf("-o=p  set the output folder path to p              (default: \"./viewer_data/maps\")\n");
	printf("-t=p  set the game data folder path to p           (default: \"\" -> no textures)\n");
	printf("-s=N  set the longest image dimension to N pixels  (default: 1024)\n");
	printf("-z=N  don't draw anything above height N           (default: 64 units above the highest item/spawn)\n");
	printf("\n");
	printf("The input path is either\n");
	printf("- a Q3/QL .bsp file path\n");
	printf("- a folder path with Q3/QL .bsp files\n");
	printf("For a map called $(map).bsp, the output is $(map).png and $(map).txt and $(map).mapinfo.\n");
	printf("Run viewer_data_gen afterwards to create the .mapinfo files the viewer loads.\n");
	printf("\n");
	printf("The game data folder is where the extracted .pk3 files are, i.e. the folder with the 'textures' folder in it.\n");
	printf("Without it, the maps are drawn with their lighting only.\n");
	printf("Make sure all the folders with textures are in there (e.g. \"models\") and not just \"textures\".\n");
	printf("\n");
	printf("If a map's file name isn't the name you want for the image, add an entry to viewer_data/map_aliases.txt.\n");
}

static bool KeepOnlyMaps(const char* name, u64 /*size*/, void* /*userData*/)
{
	return udtString::EndsWithNoCase(udtString::NewConstRef(name), ".bsp");
}

int udt_main(int argc, char** argv)
{
	if(argc < 2)
	{
		PrintHelp();
		return 0;
	}

	Config config;
	config.OutputPath = udtString::NewConstRef("./viewer_data/maps");
	config.TexturesPath = udtString::NewEmptyConstant();
	config.ImageSize = 1024;
	config.MaxHeight = 0.0f;
	config.MaxHeightSet = false;

	for(int i = 1; i < argc - 1; ++i)
	{
		const udtString arg = udtString::NewConstRef(argv[i]);
		if(udtString::StartsWith(arg, "-o="))
		{
			config.OutputPath = udtString::NewConstRef(argv[i] + 3);
		}
		else if(udtString::StartsWith(arg, "-t="))
		{
			config.TexturesPath = udtString::NewConstRef(argv[i] + 3);
		}
		else if(udtString::StartsWith(arg, "-s="))
		{
			config.ImageSize = (u32)udt_clamp(atoi(argv[i] + 3), 64, MAX_IMAGE_SIZE);
		}
		else if(udtString::StartsWith(arg, "-z="))
		{
			config.MaxHeight = (f32)atof(argv[i] + 3);
			config.MaxHeightSet = true;
		}
	}

	if(!IsValidDirectory(config.OutputPath.GetPtr()))
	{
		fprintf(stderr, "ERROR: The output path doesn't exist. Set it with -o\n");
		PrintHelp();
		return 1;
	}

	const udtString inputPath = udtString::NewConstRef(argv[argc - 1]);
	MapImageGenerator generator(config);
	bool success = true;
	bool inputFound = false;
	if(IsValidDirectory(inputPath.GetPtr()))
	{
		udtFileListQuery query;
		query.FolderPath = inputPath;
		query.FileFilter = &KeepOnlyMaps;
		if(GetDirectoryFileList(query))
		{
			for(u32 f = 0; f < query.Files.GetSize(); ++f)
			{
				success = generator.ProcessMap(query.Files[f].Path) && success;
			}
		}
		if(query.Files.GetSize() > 0)
		{
			inputFound = true;
		}
	}
	else if(IsValidFile(inputPath.GetPtr()))
	{
		inputFound = true;
		success = generator.ProcessMap(inputPath);
	}
	else
	{
		fprintf(stderr, "ERROR: The last argument is not a valid file/directory path\n");
		PrintHelp();
		return 1;
	}

	if(!inputFound)
	{
		fprintf(stderr, "ERROR: No input map found\n");
		return 1;
	}

	return success ? 0 : 1;
}
