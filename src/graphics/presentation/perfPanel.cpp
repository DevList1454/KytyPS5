#include "graphics/presentation/perfPanel.h"

#include "fonts/roboto_condensed_bold_ttf.h"
#include "fonts/roboto_condensed_regular_ttf.h"
#include "fonts/roboto_condensed_semibold_ttf.h"
#include "kytyGitVersion.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdarg>
#include <cstdio>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace Libs::Graphics::PerfPanel {

namespace {

// Sizes are in units of a 1080th of the picture's height, letters by their em.
constexpr float Em         = 15.0f, SmallEm = 13.0f, Line = 21.0f;
constexpr float LineAscent = 15.6f;                        // a line's baseline under its top
constexpr float Cap        = 1456.0f / 2048.0f;            // Roboto Condensed's capitals, of the em
constexpr float FontHeight = (1900.0f + 500.0f) / 2048.0f; // its ascent and descent, which ImGui's size means

constexpr ImU32 White = IM_COL32(255, 255, 255, 255), Value = IM_COL32(240, 240, 240, 255), Label = IM_COL32(196, 201, 206, 255),
                Small = IM_COL32(170, 178, 186, 255), Gold = IM_COL32(243, 198, 107, 255);
constexpr ImU32 Blue = IM_COL32(90, 169, 255, 255), Red = IM_COL32(255, 107, 107, 255), Meter = IM_COL32(76, 155, 245, 255);
constexpr ImU32 Hairline = IM_COL32(255, 255, 255, 28), Track = IM_COL32(255, 255, 255, 26), Empty = IM_COL32(255, 255, 255, 20);
// What the render thread did, and what waits (Rest: for the game, or idle).
constexpr ImU32 Work = IM_COL32(169, 185, 201, 255), Rest = IM_COL32(255, 255, 255, 61);
// The GPU thread's kinds of work, and its waits (greys): told apart by eyes that miss a color too, each beside the next.
constexpr ImU32 KindCompute = IM_COL32(61, 143, 240, 255), KindWeaving = IM_COL32(232, 112, 58, 255), KindDraws = IM_COL32(18, 163, 180, 255),
                KindCommands = IM_COL32(196, 140, 28, 255), KindMemory = IM_COL32(79, 174, 58, 255), KindRequests = IM_COL32(221, 85, 144, 255),
                KindShaders = IM_COL32(152, 135, 239, 255), WaitCard = IM_COL32(139, 149, 158, 255);
// Memory, light to dark.
constexpr ImU32 Mem1 = IM_COL32(211, 222, 232, 255), Mem2 = IM_COL32(157, 178, 198, 255), Mem3 = IM_COL32(111, 135, 157, 255),
                Mem4 = IM_COL32(80, 101, 120, 255);
constexpr ImU32 Hatched = 1; // (not a color: drawn as stripes)

constexpr const char* Name = "DevList1454";

[[gnu::format(printf, 1, 2)]] std::string Text(const char* format, ...) {
	std::array<char, 96> line {};
	va_list              arguments;
	va_start(arguments, format);
	std::vsnprintf(line.data(), line.size(), format, arguments);
	va_end(arguments);
	return line.data();
}

// 12345 as "12,345".
std::string Count(double value) {
	std::string digits = Text("%.0f", std::max(value, 0.0));
	for (size_t at = digits.size(); at > 3;) digits.insert(at -= 3, ",");
	return digits;
}
// A count a frame: whole, or a tenth where it is less than one.
std::string PerFrame(double value) {
	return value > 0 && value < 0.95 ? Text("%.1f", std::max(value, 0.1)) : Count(value);
}

// A frame's time, in ms, or in seconds from one on: its number and its unit.
std::pair<std::string, const char*> Time(double ms, bool tenths) {
	if (ms >= 999.5) return {Text("%.1f", ms / 1000.0), " s"};
	return {tenths && ms < 99.95 ? Text("%.1f", ms) : Text("%.0f", ms), " ms"};
}

struct Part {
	ImU32  color;
	double size;
};
struct Key {
	ImU32       color;
	std::string text;
};

class Painter {
public:
	Painter(ImDrawList& list, const Fonts& fonts, ImVec2 origin, float unit): m_list(list), m_fonts(fonts), m_origin(origin), m_unit(unit) {}

	[[nodiscard]] float X(float x) const { return m_origin.x + x * m_unit; }
	[[nodiscard]] float Y(float y) const { return m_origin.y + y * m_unit; }
	// A length of `units`, at least a pixel.
	[[nodiscard]] float Thin(float units) const { return std::max(std::round(units * m_unit), 1.0f); }

	[[nodiscard]] float Size(float em) const { return em * FontHeight * m_unit; }
	[[nodiscard]] float Width(ImFont* font, float em, std::string_view text) const {
		return font->CalcTextSizeA(Size(em), FLT_MAX, 0.0f, text.data(), text.data() + text.size()).x / m_unit;
	}
	[[nodiscard]] const ImFontGlyph* Glyph(ImFont* font, float em, char character) const {
		return font->GetFontBaked(Size(em))->FindGlyph(static_cast<ImWchar>(character));
	}
	// One line with its baseline at `y`; `x`: its left end, or with `right` its right one. Returns its width.
	float Put(ImFont* font, float em, ImU32 color, float x, float y, std::string_view text, bool right = false) {
		const float width = Width(font, em, text);
		const float top   = std::round(Y(y)) - font->GetFontBaked(Size(em))->Ascent;
		m_list.AddText(font, Size(em), {X(right ? x - width : x), top}, color, text.data(), text.data() + text.size());
		return width;
	}
	void Fill(float x0, float y0, float x1, float y1, ImU32 color) {
		m_list.AddRectFilled({std::round(X(x0)), std::round(Y(y0))}, {std::round(X(x1)), std::round(Y(y1))}, color);
	}
	void Across(float x0, float x1, float y, ImU32 color) {
		const float top = std::round(Y(y));
		if (x1 > x0) m_list.AddRectFilled({std::round(X(x0)), top}, {std::round(X(x1)), top + Thin(1.0f)}, color);
	}

	void Background(float width, float height) {
		const ImVec2 low = m_origin, high {X(width), Y(height)};
		const float  radius = 8.0f * m_unit;
		const int    first  = m_list.VtxBuffer.Size;
		m_list.AddRectFilled(low, high, White, radius);
		// (From the top's color to the bottom's, 20% see-through.)
		constexpr float Top[3] {21, 26, 32}, Bottom[3] {8, 11, 14};
		for (int i = first; i < m_list.VtxBuffer.Size; ++i) {
			auto&       vertex = m_list.VtxBuffer[i];
			const float at     = std::clamp((vertex.pos.y - low.y) / std::max(high.y - low.y, 1.0f), 0.0f, 1.0f);
			const auto  mix    = [&](int c) { return static_cast<int>(std::lround(Top[c] + (Bottom[c] - Top[c]) * at)); };
			const int   alpha  = static_cast<int>((vertex.col >> IM_COL32_A_SHIFT) & 255u) * 204 / 255;
			vertex.col         = IM_COL32(mix(0), mix(1), mix(2), alpha);
		}
		m_list.AddRect(low, high, IM_COL32(255, 255, 255, 26), radius, 0, Thin(1.0f));
	}

	// A number and its unit, small and gray, ending at `x`.
	struct Piece {
		std::string number, unit;
	};
	float Values(float x, float baseline, std::span<const Piece> pieces) {
		float width = 0;
		for (size_t i = pieces.size(); i-- > 0;) {
			if (!pieces[i].unit.empty()) width += Put(m_fonts.regular, SmallEm, Small, x - width, baseline, pieces[i].unit, true);
			width += Put(m_fonts.semibold, Em, Value, x - width, baseline, pieces[i].number, true);
		}
		return width;
	}
	float ValueAt(float x, float baseline, const std::string& number, const std::string& unit = {}) {
		const Piece piece {number, unit};
		return Values(x, baseline, {&piece, 1});
	}

	// Parts of a whole side by side, a gap between them; `rest`: what they leave of `whole` (0: they fill the bar).
	void Bar(float x0, float x1, float y, std::span<const Part> parts, double whole) {
		constexpr float Height = 10.0f, Gap = 2.0f;
		double          sum = 0;
		float           gaps = 0;
		for (const auto& part: parts)
			if (part.size > 0) sum += part.size, gaps += Gap;
		const double all  = std::max(whole, sum);
		const double rest = all - sum;
		if (all <= 0) return Fill(x0, y, x1, y + Height, Empty);
		if (rest <= all * 0.002) gaps -= Gap;
		const float room = x1 - x0 - std::max(gaps, 0.0f);
		float       x    = x0;
		for (const auto& part: parts) {
			if (part.size <= 0) continue;
			const float end = x + static_cast<float>(part.size / all) * room;
			if (part.color == Hatched) Stripes(x, y, end, y + Height);
			else Fill(x, y, std::max(end, x + 1.0f / m_unit), y + Height, part.color);
			x = end + Gap;
		}
		if (x < x1) Fill(x, y, x1, y + Height, Empty);
	}
	void Stripes(float x0, float y0, float x1, float y1) {
		Fill(x0, y0, x1, y1, IM_COL32(255, 255, 255, 15));
		m_list.PushClipRect({std::round(X(x0)), std::round(Y(y0))}, {std::round(X(x1)), std::round(Y(y1))}, true);
		const float height = y1 - y0;
		for (float x = x0 - height; x < x1; x += 5.5f)
			m_list.AddLine({X(x), Y(y1)}, {X(x + height), Y(y0)}, IM_COL32(255, 255, 255, 105), std::max(1.3f * m_unit, 1.0f));
		m_list.PopClipRect();
	}
	// Up to three a line, on the same columns for every bar.
	void Keys(float x0, float y, std::span<const Key> keys) {
		constexpr float Columns[3] {0.0f, 119.5f, 261.0f};
		for (size_t i = 0; i < keys.size(); ++i) {
			const float x = x0 + Columns[i % 3], baseline = y + Line * static_cast<float>(i / 3) + LineAscent;
			if (keys[i].color == Hatched) Stripes(x, baseline - 10.5f, x + 8.0f, baseline + 1.5f);
			else Fill(x, baseline - 10.5f, x + 8.0f, baseline + 1.5f, keys[i].color);
			Put(m_fonts.regular, Em, Label, x + 13.0f, baseline, keys[i].text);
		}
	}

	// A title with a hairline to the end of its column, or to the text there.
	void Title(float x0, float x1, float y, const std::string& text, const std::string& right = {}, const std::string& shorter = {}) {
		const float end = x0 + Put(m_fonts.semibold, Em, White, x0, y + LineAscent, text);
		const bool  fits = right.empty() || end + 8.0f + Width(m_fonts.regular, Em, right) <= x1;
		const auto& note = fits ? right : shorter;
		const float stop = note.empty() ? x1 : x1 - Put(m_fonts.regular, Em, Label, x1, y + LineAscent, note, true) - 6.0f;
		if (stop - end > 22.0f) Across(end + 8.0f, stop, y + 10.0f, Hairline);
	}
	static constexpr float GraphTopMs = 50.0f;
	// The frame times: a line over a fading fill, stutters red; dotted lines at 60 and 30 fps, named at their left end
	// ("60 fps") or outside at the right ("60").
	void Graph(float x0, float y0, float width, float height, const Data& data, bool named_outside) {
		const auto y = [&](float ms) { return GraphY(y0, height, ms); };
		for (const int fps: {60, 30}) {
			const float at  = y(1000.0f / static_cast<float>(fps));
			const float top = std::round(Y(at));
			for (float x = x0; x < x0 + width - 1.0f; x += 6.0f)
				m_list.AddRectFilled({X(x), top}, {X(x + 2.0f), top + Thin(1.0f)}, IM_COL32(255, 255, 255, 66));
		}
		if (data.graph_ms.size() >= 2 && data.graph_stutter.size() == data.graph_ms.size()) FrameLine(x0, width, y0, height, data);
		// (The names over the line, which a game at 60 fps draws right there.)
		for (const int fps: {60, 30}) {
			const float at = y(1000.0f / static_cast<float>(fps));
			if (named_outside) Put(m_fonts.regular, SmallEm, Label, x0 + width + 22.0f, at + 4.5f, Text("%d", fps), true);
			else Put(m_fonts.regular, 12.0f, Label, x0 + 1.0f, at - 4.0f, Text("%d fps", fps));
		}
	}
	static float GraphY(float y0, float height, float ms) { return y0 + height - std::min(ms / GraphTopMs, 1.0f) * height; }
	void         FrameLine(float x0, float width, float y0, float height, const Data& data) {
		constexpr float Step = 2.0f;
		const auto      y    = [&](float ms) { return GraphY(y0, height, ms); };
		const auto      n    = data.graph_ms.size();
		m_list.PushClipRect({X(x0), Y(y0 - 2.0f)}, {X(x0 + width), Y(y0 + height)}, true);
		const auto x = [&](size_t i) {
			return x0 + width - (static_cast<float>(n - 1 - i) + static_cast<float>(data.graph_phase)) * Step;
		};
		// (The newest step, still running, goes on to the edge.)
		std::vector<ImVec2>  points;
		std::vector<uint8_t> red;
		for (size_t i = 0; i < n; ++i) {
			if (data.graph_ms[i] < 0) continue;
			points.push_back({X(x(i)), Y(y(data.graph_ms[i]))});
			red.push_back(data.graph_stutter[i]);
		}
		if (points.size() >= 2) {
			points.push_back({X(x0 + width), points.back().y});
			red.push_back(red.back());
			const float bottom = Y(y0 + height), full = height * m_unit;
			for (size_t begin = 0; begin + 1 < points.size();) {
				const auto is_red = [&](size_t i) { return red[i] != 0 || red[i + 1] != 0; };
				size_t     end    = begin;
				while (end + 1 < points.size() && is_red(end) == is_red(begin)) ++end;
				const bool stutter = is_red(begin);
				const auto shade   = [&](float at) {
					const float up    = (bottom - at) / full;
					const float alpha = stutter ? 0.55f * up : 0.34f * std::min(up / 0.3f, 1.0f);
					return ((stutter ? Red : Blue) & ~IM_COL32_A_MASK) |
					       static_cast<ImU32>(std::lround(std::clamp(alpha, 0.0f, 1.0f) * 255.0f)) << IM_COL32_A_SHIFT;
				};
				const auto  count = static_cast<int>(end - begin);
				const auto  white = ImGui::GetFontTexUvWhitePixel();
				const auto  first = static_cast<ImDrawIdx>(m_list._VtxCurrentIdx);
				const ImU32 none  = (stutter ? Red : Blue) & ~IM_COL32_A_MASK;
				m_list.PrimReserve(count * 6, (count + 1) * 2);
				for (int i = 0; i < count; ++i)
					for (const int corner: {0, 2, 3, 0, 3, 1}) m_list.PrimWriteIdx(static_cast<ImDrawIdx>(first + i * 2 + corner));
				for (size_t i = begin; i <= end; ++i) {
					m_list.PrimWriteVtx(points[i], white, shade(points[i].y));
					m_list.PrimWriteVtx({points[i].x, bottom}, white, none);
				}
				m_list.AddPolyline(points.data() + begin, count + 1, stutter ? Red : Blue, 1.7f * m_unit);
				begin = end;
			}
		}
		m_list.PopClipRect();
	}

	// The upscaler at the left and frame generation at the right, each a tag and a text.
	void Pipeline(float x0, float x1, float y, const Data& data) {
		const float baseline = y + LineAscent;
		if (!data.upscaler.empty()) {
			float x = x0 + Tag(x0, y, data.upscaler) + 7.0f;
			if (!data.upscale_from.empty()) {
				x += Put(m_fonts.regular, Em, Label, x, baseline, data.upscale_from) + 5.0f;
				const float middle = Y(baseline - 5.3f), end = X(x + 12.0f), thick = std::max(1.2f * m_unit, 1.0f);
				m_list.AddLine({X(x), middle}, {end, middle}, Label, thick);
				m_list.AddLine({end - 3.6f * m_unit, middle - 3.2f * m_unit}, {end, middle}, Label, thick);
				m_list.AddLine({end - 3.6f * m_unit, middle + 3.2f * m_unit}, {end, middle}, Label, thick);
				x += 17.0f;
			}
			Put(m_fonts.regular, Em, Label, x, baseline, data.upscale_to);
		}
		if (!data.generator.empty()) {
			const float width = Put(m_fonts.regular, Em, Label, x1, baseline, data.generated_from, true);
			Tag(x1 - width - 7.0f - Width(m_fonts.semibold, SmallEm, data.generator) - 14.0f, y, data.generator);
		}
	}
	float Tag(float x, float y, const std::string& text) {
		const float width = Width(m_fonts.semibold, SmallEm, text) + 14.0f;
		m_list.AddRect({std::round(X(x)), std::round(Y(y + 1.5f))}, {std::round(X(x + width)), std::round(Y(y + 19.5f))},
		               IM_COL32(255, 255, 255, 56), 2.0f * m_unit, 0, Thin(1.0f));
		Put(m_fonts.semibold, SmallEm, White, x + 7.0f, y + 15.0f, text);
		return width;
	}

	// The frame rate, large: its first digit's ink at `x`, every digit as wide as the next, so nothing beside it moves.
	void Number(float x, float baseline, uint32_t value) {
		constexpr float Large = 68.0f;
		const auto      digits = std::to_string(std::min(value, 999u));
		const float     pitch  = Glyph(m_fonts.bold, Large, '0')->AdvanceX / m_unit - 1.0f;
		const float     left   = x - Glyph(m_fonts.bold, Large, digits.front())->X0 / m_unit;
		for (size_t i = 0; i < digits.size(); ++i)
			Put(m_fonts.bold, Large, White, left + pitch * static_cast<float>(i), baseline, std::string_view(digits).substr(i, 1));
		Put(m_fonts.regular, Em, Label, left + pitch * static_cast<float>(digits.size()) + 5.0f, baseline, "fps");
	}

	ImDrawList&  m_list;
	const Fonts& m_fonts;
	ImVec2       m_origin;
	float        m_unit;
};

// The header both panels share: the number's top and baseline under the panel's padding.
constexpr float HeadHeight = 59.0f, HeadTop = 4.3f, HeadBase = 53.0f;

ImVec2 DrawSimple(ImDrawList& list, const Fonts& fonts, const Data& data, ImVec2 corner, float unit) {
	constexpr float Width = 272.0f, PadX = 16.0f, PadY = 14.0f, Inner = Width - 2.0f * PadX, GraphHeight = 66.0f, GraphWidth = 218.0f;
	const bool      line   = !data.upscaler.empty() || !data.generator.empty();
	const float     height = PadY + HeadHeight + 8.0f + GraphHeight + (line ? 8.0f + Line : 0.0f) + PadY;
	Painter         p(list, fonts, {corner.x - Width * unit, corner.y}, unit);
	p.Background(Width, height);
	p.Number(PadX, PadY + HeadBase, data.fps);
	// The name over the two figures, as wide as they are; the gaps between the three alike.
	constexpr float Block = 92.0f, Right = PadX + Inner, Left = Right - Block;
	const float     probe = 60.0f, at_probe = p.Width(fonts.bold, probe, Name);
	const auto*     first = p.Glyph(fonts.bold, probe, Name[0]);
	const auto*     last  = p.Glyph(fonts.bold, probe, '4');
	const float     before = first->X0 / unit, after = (last->AdvanceX - last->X1) / unit;
	const float     em = probe * Block / (at_probe - before - after), top = PadY + HeadTop, bottom = PadY + HeadBase;
	const float     gap = (bottom - top - em * Cap - 2.0f * Em * Cap) / 2.0f;
	p.Put(fonts.bold, em, Gold, Left - before * em / probe, top + em * Cap, Name);
	const float middle = top + em * Cap + gap + Em * Cap;
	p.Put(fonts.regular, Em, Label, Left - p.Glyph(fonts.regular, Em, '1')->X0 / unit, middle, "1% low");
	p.ValueAt(Right, middle, Count(data.summary.low1), " fps");
	p.Put(fonts.regular, Em, Label, Left - p.Glyph(fonts.regular, Em, 'M')->X0 / unit, bottom, "Max");
	const auto [longest, longest_unit] = Time(data.summary.max_ms, false);
	p.ValueAt(Right, bottom, longest, longest_unit);
	p.Graph(PadX, PadY + HeadHeight + 8.0f, GraphWidth, GraphHeight, data, true);
	if (line) p.Pipeline(PadX, Right, PadY + HeadHeight + 8.0f + GraphHeight + 8.0f, data);
	return {Width * unit, height * unit};
}

std::string Ago(double seconds) {
	return seconds < 60 ? Text("%.0f s", seconds) : seconds < 3600 ? Text("%.0f min", seconds / 60) : Text("%.0f h", seconds / 3600);
}

// The GPU thread's part of a frame as a bar's parts and their keys, in one order. Its work by kind where that was sampled
// (Split::by_kind). Where not: one part, "Working" (a long frame from before the panel was on), or with `soon` the kinds
// without figures (the mean frame, in the moment the panel comes on). Uploads and the protection of the game's pages are
// one kind here ("Memory": the game's memory kept in step with the card's), command buffers handed over with the commands.
struct SplitView {
	std::vector<Part> parts;
	std::vector<Key>  keys;
};
SplitView ViewOf(const PerfOverlay::Split& split, bool known, bool soon, const char* format) {
	SplitView  view;
	const auto add = [&](ImU32 color, const char* name, double ms, bool sampled = true) {
		view.parts.push_back({color, ms});
		view.keys.push_back({color, std::string(name) + " " + (known && sampled ? Text(format, ms) : std::string("-"))});
	};
	const double card = split.gpu + split.readback + split.record;
	if (known && !split.by_kind && !soon) {
		add(Work, "Working", split.Work());
		add(WaitCard, "Card, display", card);
		add(Rest, "For game", split.guest);
		add(KindShaders, "Shaders", split.shaders);
		return view;
	}
	namespace W      = GpuThreadWork;
	const auto& work = split.work;
	const bool  kind = split.by_kind;
	if (!kind) view.parts.push_back({Work, split.Work()});
	add(KindCompute, "Compute", work[W::Compute], kind);
	add(KindWeaving, "Weaving", work[W::Weaving], kind);
	add(KindDraws, "Own draws", work[W::Draws], kind);
	add(KindCommands, "Commands", work[W::Commands] + work[W::Submits], kind);
	add(KindRequests, "Game requests", work[W::Requests], kind);
	add(KindMemory, "Memory", work[W::Uploads] + work[W::Pages], kind);
	add(KindShaders, "Shaders", split.shaders);
	add(WaitCard, "Card, display", card);
	add(Rest, "For game", split.guest);
	return view;
}

// "NVIDIA GeForce RTX 4080", "AMD Radeon RX 9070 XT (RADV NAVI48)", "AMD Ryzen 7 9700X": without the maker and the driver.
std::string ShortName(std::string name) {
	if (const auto at = name.find(" ("); at != std::string::npos) name.erase(at);
	for (const std::string_view maker: {"NVIDIA ", "GeForce ", "AMD ", "Radeon ", "Intel ", "Core "})
		if (name.starts_with(maker)) name.erase(0, maker.size());
	if (name.ends_with(" GPU")) name.erase(name.size() - 4); // ("RTX 3070 Laptop GPU")
	return name;
}

// Enough of what the GPU needs lies in the PC's memory to be felt. (A few images may on any PC.)
bool VideoIsShort(const VideoMemory& video) {
	return video.in_ram >= uint64_t {256} << 20u;
}

ImVec2 DrawDetailed(ImDrawList& list, const Fonts& fonts, const Data& data, ImVec2 corner, float unit) {
	constexpr float Width = 610.0f, Height = 704.0f, PadX = 18.0f, PadY = 14.0f;
	constexpr float L0 = PadX, L1 = PadX + 362.0f, R0 = L1 + 28.0f, R1 = Width - PadX;
	constexpr float TitleGap = 5.0f;
	const auto&     frame    = data.summary.split;
	const auto&     machine  = data.machine;
	const bool      known    = data.summary.frames != 0;
	Painter         p(list, fonts, {corner.x - Width * unit, corner.y}, unit);
	p.Background(Width, Height);
	p.Fill(L1 + 14.0f, PadY, L1 + 14.0f + p.Thin(1.0f) / unit, Height - PadY, IM_COL32(255, 255, 255, 20));

	// The frame rate and the four figures beside it, evenly spaced.
	p.Number(L0, PadY + HeadBase, data.fps);
	constexpr float FirstFigure = L0 + 144.0f, LastFigure = L1 - 34.0f;
	const struct {
		const char*                         name;
		std::pair<std::string, const char*> value;
	} figures[] {{"Frame", Time(frame.frame, true)},
	             {"1% low", {Count(data.summary.low1), " fps"}},
	             {"p99", Time(data.summary.p99_ms, true)},
	             {"Max", Time(data.summary.max_ms, false)}};
	for (size_t i = 0; i < std::size(figures); ++i) {
		const float x = FirstFigure + (LastFigure - FirstFigure) / 3.0f * static_cast<float>(i);
		p.Put(fonts.regular, Em, Label, x, PadY + HeadBase - Line, figures[i].name);
		const float width = p.Put(fonts.semibold, Em, Value, x, PadY + HeadBase, figures[i].value.first);
		p.Put(fonts.regular, SmallEm, Small, x + width, PadY + HeadBase, figures[i].value.second);
	}
	const bool  line        = !data.upscaler.empty() || !data.generator.empty();
	const float graph_top   = PadY + HeadHeight + 8.0f;
	const float graph_height = line ? 111.0f : 111.0f + 4.0f + Line;
	p.Graph(L0, graph_top, L1 - L0, graph_height, data, false);
	if (line) p.Pipeline(L0, L1, graph_top + graph_height + 4.0f, data);

	// Where the frame goes: the GPU's load, the render thread's time by what it did, the two kinds of helper threads.
	float      y    = 231.0f;
	const struct {
		const char* name;
		double      load;
	} stages[] {{"graphics card", machine.gpu_valid ? machine.gpu_load / 100.0 : 0.0},
	            {"GPU thread", known && frame.frame > 0 ? (frame.Work() + frame.shaders) / frame.frame : 0.0},
	            {"Record", data.record_load},
	            {"weave workers", data.weave_load},
	            {"the game", machine.game_thread}};
	const auto* busiest = std::max_element(std::begin(stages), std::end(stages), [](const auto& a, const auto& b) { return a.load < b.load; });
	p.Title(L0, L1, y, "Where the frame goes", Text("Busiest: %s, %.0f%%", busiest->name, busiest->load * 100.0),
	        Text("%s, %.0f%%", busiest->name, busiest->load * 100.0));
	y += Line + TitleGap;
	const auto stage = [&](const char* name, std::span<const Part> parts, double whole, const std::string& number, const char* unit_text) {
		p.Put(fonts.regular, Em, Value, L0, y + LineAscent, name);
		p.Bar(L0 + 108.0f, L0 + 296.0f, y + 5.5f, parts, whole);
		p.ValueAt(L1, y + LineAscent, number, unit_text);
		y += Line + 2.0f;
	};
	const auto  render = ViewOf(frame, known, true, "%.1f");
	// (The card's time in a frame: the driver's load of it, of the frame's length.)
	const double card_load = machine.gpu_valid ? machine.gpu_load / 100.0 : 0.0;
	const Part   card[] {{Work, card_load}, {Rest, machine.gpu_valid ? 1.0 - card_load : 0.0}};
	const Part  record[] {{Work, data.record_load}, {Rest, 1.0 - data.record_load}};
	const Part  weave[] {{Work, data.weave_load}, {Rest, 1.0 - data.weave_load}};
	stage("Graphics card", card, 1.0, machine.gpu_valid ? Text("%.1f", card_load * frame.frame) : "-", machine.gpu_valid ? " ms" : "");
	stage("GPU thread", render.parts, frame.frame, Text("%.1f", frame.Work() + frame.shaders), " ms");
	stage("Record", record, 1.0, Text("%.1f", data.record_load * frame.frame), " ms");
	if (data.weave_workers != 0) stage("Weave workers", weave, 1.0, Text("%.1f", data.weave_load * frame.frame), " ms");
	else stage("Weave workers", {}, 1.0, "off", "");
	p.Keys(L0, y + 2.0f, render.keys);

	// The last long frame, by the same parts.
	y               = 428.0f;
	const auto& bad = data.long_frame;
	if (bad.valid) {
		const auto made = static_cast<double>(bad.made_bytes) / (1024.0 * 1024.0);
		p.Title(L0, L1, y, Text("Last long frame: %s ms, %s ago", Count(bad.split.frame).c_str(), Ago(bad.seconds_ago).c_str()),
		        Count(made) + " MB of new memory", Count(made) + " MB new");
	} else {
		p.Title(L0, L1, y, "No long frame yet");
	}
	const auto longest = ViewOf(bad.split, bad.valid, false, "%.0f");
	p.Bar(L0, L1, y + Line + TitleGap, longest.parts, bad.split.frame);
	p.Keys(L0, y + 41.5f, longest.keys);

	// Memory: the emulator's on the card, and all of the machine's.
	y = 547.0f;
	p.Title(L0, L1, y, "Memory");
	constexpr double Gb     = 1024.0 * 1024.0 * 1024.0;
	const auto       memory = [&](float top, const char* name, std::span<const Part> of, double used, double all) {
		p.Put(fonts.regular, Em, Value, L0, top + LineAscent, name);
		const float width = all > 0 ? p.ValueAt(L1, top + LineAscent, Text("%.1f", used / Gb), Text(" of %.1f GB", all / Gb))
		                            : p.ValueAt(L1, top + LineAscent, "-");
		p.Bar(L0 + 100.0f, L1 - std::max(width, 80.0f) - 8.0f, top + 5.5f, of, all);
	};
	const auto gb = [&](const char* name, double bytes) { return Text("%s %.1f", name, bytes / Gb); };
	const auto of = [](uint64_t bytes) { return static_cast<double>(bytes); };
	const auto& video = data.video;
	const Part  on_card[] {{Mem1, of(video.textures)}, {Mem2, of(video.buffers)}, {Mem3, of(video.other)}, {Mem4, of(video.driver)},
	                       {Hatched, of(video.reserved)}};
	const Key   on_card_keys[] {{Mem1, gb("Textures", of(video.textures))}, {Mem2, gb("Buffers", of(video.buffers))},
	                            {Mem3, gb("Other", of(video.other))},       {Mem4, gb("Driver", of(video.driver))},
	                            {Hatched, gb("Reserved", of(video.reserved))}, {VideoIsShort(video) ? Gold : Empty, gb("In RAM", of(video.in_ram))}};
	memory(573.0f, "Video memory", on_card, of(video.used), of(video.budget));
	p.Keys(L0, 596.0f, on_card_keys);
	const double game = std::min(of(machine.ram_game), of(machine.ram_used));
	const double emulator = std::min(of(machine.ram_emulator), of(machine.ram_used) - game);
	const double others   = of(machine.ram_used) - game - emulator;
	const Part   ram[] {{Mem1, game}, {Mem2, emulator}, {Mem4, others}};
	const Key    ram_keys[] {{Mem1, gb("Game", game)}, {Mem2, gb("Emulator", emulator)}, {Mem4, gb("Other apps", others)}};
	memory(643.0f, "RAM", ram, of(machine.ram_used), of(machine.ram_total));
	p.Keys(L0, 666.0f, ram_keys);

	// The right column.
	p.Put(fonts.bold, Em, Gold, R0 - 0.8f, PadY + LineAscent, Name);
	p.Put(fonts.regular, Em, Gold, R1, PadY + LineAscent, data.version, true);
	y = 42.0f;
	p.Title(R0, R1, y, "Threads");
	y += Line + TitleGap;
	const struct {
		std::string name;
		double      load;
		bool        known;
	} threads[] {{"GPU thread", stages[1].load, true},
	             {"Record", data.record_load, true},
	             {data.weave_workers != 0 ? Text("Weave, %u", data.weave_workers) : "Weave", data.weave_load, data.weave_workers != 0},
	             {"Upload", data.upload_load, true},
	             {"Present", machine.present_thread, machine.valid},
	             {"Game, busiest", machine.game_thread, machine.valid},
	             {"Other programs", machine.other_programs, machine.valid}}; // (of the whole processor)
	for (const auto& thread: threads) {
		p.Put(fonts.regular, Em, Label, R0, y + LineAscent, thread.name);
		constexpr float M0 = R0 + 98.0f, M1 = R1 - 40.0f;
		p.Fill(M0, y + 8.5f, M1, y + 12.5f, Track);
		p.Fill(M0, y + 8.5f, M0 + (M1 - M0) * static_cast<float>(std::clamp(thread.load, 0.0, 1.0)), y + 12.5f, Meter);
		p.ValueAt(R1, y + LineAscent, thread.known ? Text("%.0f", thread.load * 100.0) : "-", thread.known ? "%" : "");
		y += Line;
	}
	// (A name that would meet its figure loses its last words: "RTX 4080 SUPER Laptop".)
	const auto pieces = [&](std::string name, std::span<const Painter::Piece> of) {
		const float room = R1 - R0 - p.Values(R1, y + LineAscent, of) - 6.0f;
		for (size_t at; p.Width(fonts.regular, Em, name) > room && (at = name.rfind(' ')) != std::string::npos;) name.erase(at);
		p.Put(fonts.regular, Em, Label, R0, y + LineAscent, name);
		y += Line;
	};
	const auto row = [&](const std::string& name, const std::string& number, const std::string& unit_text = {}) {
		const Painter::Piece one[] {{number, unit_text}};
		pieces(name, one);
	};
	const auto title = [&](float top, const char* name) {
		y = top;
		p.Title(R0, R1, y, name);
		y += Line + TitleGap;
	};
	title(226.0f, "Weave, per frame");
	const double draws = data.draws_workers + data.draws_own;
	if (data.weave_workers != 0) {
		row("Parcels opened", Text("%.0f of %.0f", data.parcels_opened, data.parcels));
		row("Late, refused", PerFrame(data.parcels_late) + ", " + PerFrame(data.parcels_refused));
		const Painter::Piece share[] {{Count(data.draws_workers) + Text(" (%.0f", draws > 0 ? data.draws_workers / draws * 100.0 : 0.0), "%"},
		                              {")", ""}};
		pieces("Worker draws", share);
	} else {
		row("Parcels opened", "off");
		row("Late, refused", "-");
		row("Worker draws", "-");
	}
	title(326.0f, "Traffic, per frame");
	const double uploaded = data.upload_bytes / (1024.0 * 1024.0);
	row("Uploaded", uploaded < 100 ? Text("%.1f", uploaded) : Count(uploaded), " MB");
	row("Read back", PerFrame(data.readbacks));
	row("Page faults", PerFrame(data.page_faults));
	row("Presented, replaced", Count(data.presented) + ", " + Count(data.replaced), " /s");
	title(447.0f, "Stalls");
	const auto [compiled, compiled_unit] = Time(data.compile_ms, false);
	row("Shaders in play", Count(static_cast<double>(data.compiles)) + ", " + compiled, compiled_unit);
	const auto [read, read_unit] = Time(data.slowest_read_ms, false);
	row("Slowest file read", read, read_unit);
	title(526.0f, "Machine");
	row(ShortName(machine.gpu_name), machine.gpu_clock != 0 ? Count(machine.gpu_clock) : "-", machine.gpu_clock != 0 ? " MHz" : "");
	const Painter::Piece heat[] {{machine.gpu_temperature != 0 ? Text("%u", machine.gpu_temperature) : "-", machine.gpu_temperature != 0 ? "\xC2\xB0" "C" : ""},
	                             {machine.gpu_power != 0 ? Text(", %u", machine.gpu_power) : "", machine.gpu_power != 0 ? " W" : ""}};
	pieces(machine.pcie_lanes != 0 ? Text("PCIe %u.0 x%u", machine.pcie_generation, machine.pcie_lanes) : "", heat);
	// (A hybrid processor: its performance cores' clock.)
	double     clock = 0;
	uint32_t   clocked = 0;
	const auto top_class = machine.core_class.empty() ? 0 : *std::max_element(machine.core_class.begin(), machine.core_class.end());
	for (size_t i = 0; i < machine.core_clock.size(); ++i)
		if (machine.core_clock[i] != 0 && (i >= machine.core_class.size() || machine.core_class[i] == top_class))
			clock += machine.core_clock[i], ++clocked;
	row(ShortName(machine.cpu_name), clocked != 0 ? Text("%.1f", clock / clocked / 1000.0) : "-", clocked != 0 ? " GHz" : "");
	row(machine.ram_soldered || machine.ram_modules == 0 ? "RAM" : Text(machine.ram_modules == 1 ? "RAM, %u stick" : "RAM, %u sticks", machine.ram_modules),
	    machine.ram_speed != 0 ? Count(machine.ram_speed) : "-", machine.ram_speed != 0 ? " MT/s" : "");
	const auto stands_out = StandsOut(data);
	// (Nothing is said before the first look at the machine.)
	if (machine.valid || !stands_out.empty())
		p.Put(fonts.semibold, Em, stands_out.empty() ? Label : Gold, R0, 667.0f + LineAscent, stands_out.empty() ? "Nothing stands out" : stands_out);
	if (const auto cores = static_cast<float>(machine.core_load.size()); cores > 0) {
		constexpr float CoresTop = 640.0f, CoresHeight = 18.0f;
		const float     gap  = cores <= 32 ? 2.0f : 1.0f;
		const float     each = (R1 - R0 - gap * (cores - 1.0f)) / cores;
		for (size_t i = 0; i < machine.core_load.size(); ++i) {
			const float x = R0 + static_cast<float>(i) * (each + gap);
			p.Fill(x, CoresTop, x + each, CoresTop + CoresHeight, IM_COL32(255, 255, 255, 23));
			p.Fill(x, CoresTop + CoresHeight * (1.0f - std::clamp(machine.core_load[i], 0.0f, 1.0f)), x + each, CoresTop + CoresHeight, Meter);
		}
	}
	return {Width * unit, Height * unit};
}

} // namespace

Fonts AddFonts(ImFontAtlas& atlas) {
	const auto add = [&](const uint8_t* data, size_t size, const char* name) {
		ImFontConfig config;
		config.FontDataOwnedByAtlas = false;
		std::snprintf(config.Name, sizeof(config.Name), "%s", name);
		return atlas.AddFontFromMemoryTTF(const_cast<uint8_t*>(data), static_cast<int>(size), 16.0f, &config);
	};
	return {add(ROBOTO_CONDENSED_REGULAR_TTF, sizeof(ROBOTO_CONDENSED_REGULAR_TTF), "Roboto Condensed"),
	        add(ROBOTO_CONDENSED_SEMIBOLD_TTF, sizeof(ROBOTO_CONDENSED_SEMIBOLD_TTF), "Roboto Condensed SemiBold"),
	        add(ROBOTO_CONDENSED_BOLD_TTF, sizeof(ROBOTO_CONDENSED_BOLD_TTF), "Roboto Condensed Bold")};
}

std::string Version() {
	// (A release built before its tag is made is given it: -DKYTY_RELEASE_TAG=v20261221.)
	const std::string tag = KYTY_RELEASE_TAG, described = KYTY_GIT_VERSION;
	if (!tag.empty()) return tag;
	return described.starts_with('v') && described.find('-') == std::string::npos ? described : KYTY_GIT_HASH;
}

std::string StandsOut(const Data& data) {
	const auto& machine = data.machine;
	if (data.safe_gpu_mode) return "Safe GPU mode is on"; // (about 37 % slower)
	if (VideoIsShort(data.video)) return "Short of video memory"; // (not full: textures are put elsewhere before it is)
	if (machine.ram_total != 0 && machine.ram_total - std::min(machine.ram_total, machine.ram_used) < uint64_t {1} << 30u) return "RAM is nearly full";
	if (machine.on_battery) return "Running on battery";
	if (machine.other_programs >= 0.2f) return Text("Other programs use %.0f%%", static_cast<double>(machine.other_programs) * 100.0);
	// (Less than PCIe 3.0 x8: 8 GB/s. Judged while the card works, since some rest at a lower speed.)
	if (machine.pcie_lanes != 0 && machine.gpu_load >= 50 && machine.pcie_lanes << machine.pcie_generation < 8u << 3u)
		return Text("Slow slot: PCIe %u.0 x%u", machine.pcie_generation, machine.pcie_lanes);
	if (machine.ram_modules == 1 && !machine.ram_soldered) return "Only one RAM stick";
	if (machine.valid && data.weave_workers == 0 && !data.mode4) return "The weave is off";
	return {};
}

size_t GraphSlots(bool detailed) {
	return detailed ? 183 : 111; // (one step over the graph's width in steps of 2 units, and one before its left end)
}

ImVec2 Draw(ImDrawList& list, const Fonts& fonts, const Data& data, ImVec2 corner, float unit) {
	return data.detailed ? DrawDetailed(list, fonts, data, corner, unit) : DrawSimple(list, fonts, data, corner, unit);
}

ImVec2 DrawNote(ImDrawList& list, const Fonts& fonts, const std::string& text, float fraction, ImVec2 corner, float unit) {
	constexpr float PadX = 16.0f, PadY = 9.0f, NoteEm = 16.0f, NoteLine = 23.0f;
	const Painter   measure(list, fonts, corner, unit);
	std::vector<std::string_view> lines;
	for (std::string_view rest = text; !rest.empty();) {
		const auto end = rest.find('\n');
		lines.push_back(rest.substr(0, end));
		rest = end == std::string_view::npos ? std::string_view() : rest.substr(end + 1);
	}
	const bool bar   = fraction >= 0.0f;
	float      width = bar ? 240.0f : 0.0f;
	for (const auto line: lines) width = std::max(width, measure.Width(fonts.regular, NoteEm, line));
	const float height = PadY * 2.0f + NoteLine * static_cast<float>(lines.size()) + (bar ? 10.0f : 0.0f);
	Painter     p(list, fonts, {corner.x - (width + 2.0f * PadX) * unit, corner.y}, unit);
	p.Background(width + 2.0f * PadX, height);
	float y = PadY;
	for (const auto line: lines) {
		p.Put(fonts.regular, NoteEm, Value, PadX, y + 16.8f, line);
		y += NoteLine;
	}
	if (bar) {
		p.Fill(PadX, y + 3.0f, PadX + width, y + 7.0f, Track);
		p.Fill(PadX, y + 3.0f, PadX + width * std::clamp(fraction, 0.0f, 1.0f), y + 7.0f, Meter);
	}
	return {(width + 2.0f * PadX) * unit, height * unit};
}

} // namespace Libs::Graphics::PerfPanel
