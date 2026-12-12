#include "Fonts.h"

#include "../../Definitions/Interfaces/IMatSystemSurface.h"
#include "../../SDK.h"
#ifndef TEXTMODE
#include "../../../Features/ImGui/Render.h"
#endif
#include <ranges>

void CFonts::Reload(float flDPI, bool bOutline)
{
	SDK::CInitTimingScope tReload("Fonts.Reload");
#ifndef TEXTMODE
	auto tRenderLock = F::Render.LockFrame();
#endif

	int iFlags = !bOutline ? FONTFLAG_ANTIALIAS : FONTFLAG_ANTIALIAS | FONTFLAG_DROPSHADOW;

	m_mFonts[FONT_OVERLAY] = { "Verdana", int(roundf(12.f * flDPI)), iFlags, 0 };
	m_mFonts[FONT_INDICATORS] = { "Verdana", int(roundf(13.f * flDPI)), iFlags, 0 };

	for (auto& fFont : m_mFonts | std::views::values)
	{
		if (fFont.m_dwFont = I::MatSystemSurface->CreateFont())
			I::MatSystemSurface->SetFontGlyphSet(fFont.m_dwFont, fFont.m_szName, fFont.m_nTall, fFont.m_nWeight, 0, 0, fFont.m_nFlags);
	}
}

const Font_t& CFonts::GetFont(EFonts eFont)
{
	return m_mFonts[eFont];
}
