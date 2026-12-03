#include <filesystem>
#include <fstream>
#include "Palette.h"
#include "Hue.h"

namespace palette
{
	namespace
	{
		using namespace REX::W32;

				std::map<std::pair<std::string, int>, RE::NiSourceTexture*> g_cache;  // value: leaked on purpose (never freed)
		std::set<std::string>                                       g_failed;

		struct Rgba { std::uint8_t r, g, b, a; };

		Rgba From565(std::uint16_t c)
		{
			const int r = (c >> 11) & 31, g = (c >> 5) & 63, b = c & 31;
			return { static_cast<std::uint8_t>((r << 3) | (r >> 2)), static_cast<std::uint8_t>((g << 2) | (g >> 4)),
				static_cast<std::uint8_t>((b << 3) | (b >> 2)), 255 };
		}

		// 8 bytes of BC1-style color endpoints + indices -> 16 pixels. `fourColor` forces the 4-color mode (BC2/BC3).
		void ColorBlock(const std::uint8_t* p, Rgba out[16], bool fourColor)
		{
			const std::uint16_t c0 = p[0] | (p[1] << 8), c1 = p[2] | (p[3] << 8);
			Rgba pal[4] = { From565(c0), From565(c1), {}, {} };
			if (fourColor || c0 > c1) {
				for (int i = 0; i < 3; ++i) {
					auto mix = [&](int a, int b, int wa, int wb) {
						return static_cast<std::uint8_t>((wa * a + wb * b) / 3);
					};
					const std::uint8_t* A = &pal[0].r;
					const std::uint8_t* B = &pal[1].r;
					(&pal[2].r)[i] = mix(A[i], B[i], 2, 1);
					(&pal[3].r)[i] = mix(A[i], B[i], 1, 2);
				}
				pal[2].a = pal[3].a = 255;
			} else {
				for (int i = 0; i < 3; ++i) (&pal[2].r)[i] = static_cast<std::uint8_t>(((&pal[0].r)[i] + (&pal[1].r)[i]) / 2);
				pal[2].a = 255;
				pal[3] = { 0, 0, 0, 0 };
			}
			std::uint32_t idx = p[4] | (p[5] << 8) | (p[6] << 16) | (static_cast<std::uint32_t>(p[7]) << 24);
			for (int i = 0; i < 16; ++i) out[i] = pal[(idx >> (2 * i)) & 3];
		}

		void AlphaBlock3(const std::uint8_t* p, std::uint8_t out[16])
		{
			std::uint8_t a[8] = { p[0], p[1] };
			if (a[0] > a[1]) {
				for (int i = 1; i < 7; ++i) a[1 + i] = static_cast<std::uint8_t>(((7 - i) * a[0] + i * a[1]) / 7);
			} else {
				for (int i = 1; i < 5; ++i) a[1 + i] = static_cast<std::uint8_t>(((5 - i) * a[0] + i * a[1]) / 5);
				a[6] = 0;
				a[7] = 255;
			}
			std::uint64_t bits = 0;
			for (int i = 0; i < 6; ++i) bits |= static_cast<std::uint64_t>(p[2 + i]) << (8 * i);
			for (int i = 0; i < 16; ++i) out[i] = a[(bits >> (3 * i)) & 7];
		}

		enum class Kind { None, BC1, BC2, BC3, RGBA, BGRA };

		Kind KindOf(REX::W32::DXGI_FORMAT f)
		{
			switch (static_cast<int>(f)) {
			case 71: case 72: return Kind::BC1;
			case 74: case 75: return Kind::BC2;
			case 77: case 78: return Kind::BC3;
			case 28: case 29: return Kind::RGBA;
			case 87: case 91: return Kind::BGRA;
			default: return Kind::None;
			}
		}

		bool Decode(Kind k, const std::uint8_t* base, std::uint32_t pitch, std::uint32_t w, std::uint32_t h, std::vector<Rgba>& px)
		{
			px.assign(static_cast<std::size_t>(w) * h, Rgba{});
			if (k == Kind::RGBA || k == Kind::BGRA) {
				for (std::uint32_t y = 0; y < h; ++y)
					for (std::uint32_t x = 0; x < w; ++x) {
						const std::uint8_t* s = base + y * pitch + x * 4;
						px[y * w + x] = (k == Kind::RGBA) ? Rgba{ s[0], s[1], s[2], s[3] } : Rgba{ s[2], s[1], s[0], s[3] };
					}
				return true;
			}
			const std::uint32_t bw = (w + 3) / 4, bh = (h + 3) / 4, bs = (k == Kind::BC1) ? 8 : 16;
			for (std::uint32_t by = 0; by < bh; ++by)
				for (std::uint32_t bx = 0; bx < bw; ++bx) {
					const std::uint8_t* b = base + by * pitch + bx * bs;
					Rgba c[16];
					std::uint8_t al[16];
					if (k == Kind::BC1) {
						ColorBlock(b, c, false);
					} else if (k == Kind::BC2) {
						ColorBlock(b + 8, c, true);
						for (int i = 0; i < 16; ++i) {
							const int v = (b[i / 2] >> ((i & 1) * 4)) & 15;
							c[i].a = static_cast<std::uint8_t>(v * 17);
						}
					} else {
						ColorBlock(b + 8, c, true);
						AlphaBlock3(b, al);
						for (int i = 0; i < 16; ++i) c[i].a = al[i];
					}
					for (int i = 0; i < 16; ++i) {
						const std::uint32_t x = bx * 4 + (i & 3), y = by * 4 + (i >> 2);
						if (x < w && y < h) px[y * w + x] = c[i];
					}
				}
			return true;
		}

		bool Load(const std::string& path, std::vector<Rgba>& px, std::uint32_t& w, std::uint32_t& h)
		{
			std::string p = path;
			for (auto& c : p) if (c == '/') c = '\\';
			auto fp = std::make_unique<RE::BSResourceNiBinaryStream>(p);
			if (!fp->good()) {
				std::string lower = p;
				for (auto& c : lower) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
				if (lower.rfind("textures\\", 0) != 0) {
					p = "textures\\" + p;
					fp = std::make_unique<RE::BSResourceNiBinaryStream>(p);
				}
			}
			auto& f = *fp;
			if (!f.good()) { logger::info("SpellHue: gradient '{}' could not be opened", path); return false; }

			std::uint8_t hd[148]{};
			if (!f.read(reinterpret_cast<char*>(hd), 128)) return false;
			auto u32 = [&](int o) { return static_cast<std::uint32_t>(hd[o] | (hd[o + 1] << 8) | (hd[o + 2] << 16) | (static_cast<std::uint32_t>(hd[o + 3]) << 24)); };
			if (std::memcmp(hd, "DDS ", 4) != 0) return false;
			h = u32(12);
			w = u32(16);
			if (w == 0 || h == 0 || w > 2048 || h > 2048) return false;

			const std::uint32_t pfFlags = u32(80);
			std::uint32_t fourcc = u32(84);
			Kind kind = Kind::None;
			if (pfFlags & 4) {  // FourCC
				if (fourcc == 0x31545844) kind = Kind::BC1;       // DXT1
				else if (fourcc == 0x33545844) kind = Kind::BC2;  // DXT3
				else if (fourcc == 0x35545844) kind = Kind::BC3;  // DXT5
				else if (fourcc == 0x30315844) {                  // DX10
					if (!f.read(reinterpret_cast<char*>(hd + 128), 20)) return false;
					kind = KindOf(static_cast<REX::W32::DXGI_FORMAT>(u32(128)));
				}
			} else if ((pfFlags & 0x40) && u32(88) == 32) {  // uncompressed 32-bit
				kind = (u32(92) == 0x00ff0000) ? Kind::BGRA : Kind::RGBA;
			}
			if (kind == Kind::None) { logger::info("SpellHue: gradient '{}' has an unsupported format", path); return false; }

			std::uint32_t pitch, bytes;
			if (kind == Kind::RGBA || kind == Kind::BGRA) {
				pitch = w * 4;
				bytes = pitch * h;
			} else {
				const std::uint32_t bs = (kind == Kind::BC1) ? 8 : 16;
				pitch = ((w + 3) / 4) * bs;
				bytes = pitch * ((h + 3) / 4);
			}
			std::vector<std::uint8_t> data(bytes);
			if (!f.read(reinterpret_cast<char*>(data.data()), bytes)) return false;
			return Decode(kind, data.data(), pitch, w, h, px);
		}

		RE::NiSourceTexture* Build(RE::NiSourceTexture* src, const std::string& path, float deg)
		{
			auto* rt = src ? src->rendererTexture : nullptr;
			if (!rt || !rt->texture) return nullptr;

			std::vector<Rgba> px;
			std::uint32_t w = 0, h = 0;
			if (!Load(path, px, w, h)) return nullptr;

			for (auto& p : px) {
				float r = p.r / 255.f, g = p.g / 255.f, b = p.b / 255.f;
				hue::RotateRGB(r, g, b, deg);
				auto q = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
				p.r = q(r); p.g = q(g); p.b = q(b);
			}

			ID3D11Device* dev = nullptr;
			rt->texture->GetDevice(&dev);
			if (!dev) return nullptr;

			RE::NiSourceTexture* result = nullptr;
			ID3D11Texture2D* fresh = nullptr;
			ID3D11ShaderResourceView* srv = nullptr;
			do {
				D3D11_TEXTURE2D_DESC nd{};
				nd.width = w;
				nd.height = h;
				nd.mipLevels = 1;
				nd.arraySize = 1;
				nd.format = static_cast<REX::W32::DXGI_FORMAT>(28);  // R8G8B8A8_UNORM
				nd.sampleDesc = { 1, 0 };
				nd.usage = D3D11_USAGE_IMMUTABLE;
				nd.bindFlags = D3D11_BIND_SHADER_RESOURCE;
				D3D11_SUBRESOURCE_DATA init{ px.data(), w * 4, 0 };
				if (dev->CreateTexture2D(&nd, &init, &fresh) < 0 || !fresh) break;

				D3D11_SHADER_RESOURCE_VIEW_DESC vd{};
				vd.format = nd.format;
				vd.viewDimension = D3D_SRV_DIMENSION_TEXTURE2D;
				vd.texture2D.mostDetailedMip = 0;
				vd.texture2D.mipLevels = 1;
				if (dev->CreateShaderResourceView(fresh, &vd, &srv) < 0 || !srv) break;

				// A new texture object that is a shallow copy of the old one, pointing at the new picture.
				// It is deliberately never freed (a few KB per hue step), so nothing can dangle.
				auto* gt = static_cast<RE::BSGraphics::Texture*>(RE::malloc(sizeof(RE::BSGraphics::Texture)));
				if (!gt) break;
				std::memcpy(static_cast<void*>(gt), static_cast<const void*>(rt), sizeof(RE::BSGraphics::Texture));
				gt->texture = fresh;
				gt->UAV = nullptr;
				gt->resourceView = srv;
				gt->width = static_cast<std::uint16_t>(w);
				gt->height = static_cast<std::uint16_t>(h);
				gt->mips = 1;
				gt->refCount = 1000;

				auto* mem = static_cast<std::uint8_t*>(RE::malloc(sizeof(RE::NiSourceTexture)));
				if (!mem) break;
				std::memcpy(mem, static_cast<const void*>(src), sizeof(RE::NiSourceTexture));
				*reinterpret_cast<volatile std::uint32_t*>(mem + 0x08) = 1000;  // NiRefObject::_refCount
				auto* nt = reinterpret_cast<RE::NiSourceTexture*>(mem);
				nt->rendererTexture = gt;
				result = nt;
				fresh = nullptr;  // owned by `gt` now
				srv = nullptr;
			} while (false);

			if (srv) srv->Release();
			if (fresh) fresh->Release();
			dev->Release();
			return result;
		}
	}

	RE::NiSourceTexture* Rotated(RE::NiSourceTexture* src, const char* path, float deg)
	{
		if (!src || !path || !*path) return nullptr;
		const int step = (static_cast<int>(std::lround(deg / 5.f)) % 72 + 72) % 72;
		if (step == 0) return nullptr;

		std::string key = path;
		for (auto& c : key) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));

		static std::mutex m;
		std::scoped_lock lock(m);
		if (g_failed.contains(key)) return nullptr;
		const auto ck = std::make_pair(key, step);
		if (auto it = g_cache.find(ck); it != g_cache.end()) return it->second;

		auto* made = Build(src, path, static_cast<float>(step) * 5.f);
		if (!made) { g_failed.insert(key); return nullptr; }
		g_cache[ck] = made;
		logger::info("SpellHue: made a {} deg copy of gradient '{}'", step * 5, path);
		return made;
	}

	std::string WriteRotated(const char* path, float deg)
	{
		if (!path || !*path) return "";
		const int step = (static_cast<int>(std::lround(deg / 5.f)) % 72 + 72) % 72;
		if (step == 0) return "";

		std::string orig = path;
		for (auto& ch : orig) if (ch == '/') ch = '\\';
		std::string low = orig;
		for (auto& ch : low) ch = static_cast<char>(std::tolower(static_cast<unsigned char>(ch)));
		const bool hasPrefix = low.rfind("textures\\", 0) == 0;
		std::string rel = hasPrefix ? low.substr(9) : low;  // path below Textures
		std::string flat = rel;
		for (auto& ch : flat) if (ch == '\\' || ch == '.') ch = '_';
		const std::string file = flat + "_" + std::to_string(step * 5) + ".dds";
		const std::string result = std::string(hasPrefix ? "Textures\\" : "") + "SpellHueGen\\" + file;

		static std::mutex m;
		static std::set<std::string> done, bad;
		std::scoped_lock lock(m);
		if (bad.contains(result)) return "";
		if (done.contains(result)) return result;

		std::vector<Rgba> px;
		std::uint32_t w = 0, h = 0;
		if (!Load(orig, px, w, h) || !w || !h) { bad.insert(result); return ""; }
		for (auto& p : px) {
			float r = p.r / 255.f, g = p.g / 255.f, b = p.b / 255.f;
			hue::RotateRGB(r, g, b, step * 5.f);
			auto q = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
			p.r = q(r); p.g = q(g); p.b = q(b);
		}

		std::error_code ec;
		std::filesystem::path dir = std::filesystem::path("Data") / "Textures" / "SpellHueGen";
		std::filesystem::create_directories(dir, ec);
		std::ofstream out(dir / file, std::ios::binary | std::ios::trunc);
		if (!out) { bad.insert(result); logger::info("SpellHue: could not write texture copy '{}'", file); return ""; }
		std::uint8_t hd[128]{};
		auto put = [&](int o, std::uint32_t v) { for (int i = 0; i < 4; ++i) hd[o + i] = static_cast<std::uint8_t>(v >> (8 * i)); };
		std::memcpy(hd, "DDS ", 4);
		put(4, 124); put(8, 0x100F); put(12, h); put(16, w); put(20, w * 4);
		put(76, 32); put(80, 0x41); put(88, 32);
		put(92, 0x00FF0000); put(96, 0x0000FF00); put(100, 0x000000FF); put(104, 0xFF000000);
		put(108, 0x1000);
		out.write(reinterpret_cast<const char*>(hd), 128);
		std::vector<std::uint8_t> row(static_cast<size_t>(w) * h * 4);
		for (size_t i = 0; i < px.size(); ++i) {
			row[i * 4 + 0] = px[i].b; row[i * 4 + 1] = px[i].g; row[i * 4 + 2] = px[i].r; row[i * 4 + 3] = px[i].a;
		}
		out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
		out.close();
		done.insert(result);
		logger::info("SpellHue: wrote {} deg texture copy '{}' ({}x{})", step * 5, file, w, h);
		return result;
	}

	bool WriteRotatedAs(const char* srcPath, float deg, const char* outRelUnderData)
	{
		const int step = (static_cast<int>(std::lround(deg / 5.f)) % 72 + 72) % 72;
		std::vector<Rgba> px;
		std::uint32_t w = 0, h = 0;
		if (!Load(srcPath, px, w, h) || !w || !h) { logger::info("SpellHue: could not read '{}' for a copy", srcPath); return false; }
		for (auto& p : px) {
			float r = p.r / 255.f, g = p.g / 255.f, b = p.b / 255.f;
			hue::RotateRGB(r, g, b, step * 5.f);
			auto q = [](float v) { return static_cast<std::uint8_t>(std::clamp(v, 0.f, 1.f) * 255.f + 0.5f); };
			p.r = q(r); p.g = q(g); p.b = q(b);
		}
		std::error_code ec;
		std::filesystem::path file = std::filesystem::path("Data") / outRelUnderData;
		std::filesystem::create_directories(file.parent_path(), ec);
		std::ofstream out(file, std::ios::binary | std::ios::trunc);
		if (!out) { logger::info("SpellHue: could not write '{}'", file.string()); return false; }
		std::uint8_t hd[128]{};
		auto put = [&](int o, std::uint32_t v) { for (int i = 0; i < 4; ++i) hd[o + i] = static_cast<std::uint8_t>(v >> (8 * i)); };
		std::memcpy(hd, "DDS ", 4);
		put(4, 124); put(8, 0x100F); put(12, h); put(16, w); put(20, w * 4);
		put(76, 32); put(80, 0x41); put(88, 32);
		put(92, 0x00FF0000); put(96, 0x0000FF00); put(100, 0x000000FF); put(104, 0xFF000000);
		put(108, 0x1000);
		out.write(reinterpret_cast<const char*>(hd), 128);
		std::vector<std::uint8_t> row(static_cast<size_t>(w) * h * 4);
		for (size_t i = 0; i < px.size(); ++i) {
			row[i * 4 + 0] = px[i].b; row[i * 4 + 1] = px[i].g; row[i * 4 + 2] = px[i].r; row[i * 4 + 3] = px[i].a;
		}
		out.write(reinterpret_cast<const char*>(row.data()), static_cast<std::streamsize>(row.size()));
		return true;
	}
}
