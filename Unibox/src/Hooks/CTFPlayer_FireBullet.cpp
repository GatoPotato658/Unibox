#include "../SDK/SDK.h"

#include "../Features/Visuals/Visuals.h"
#include "../Features/SpreadFix/SpreadFixHitscan/SpreadFixHitscan.h"
#include "../Features/EnginePrediction/EnginePrediction.h"
#include "../Features/PoseSolver/PoseSolver.h"


static int iBullet{ 0 };
static int iLastTickCount{ 0 };
MAKE_HOOK(CTFPlayer_FireBullet, S::CTFPlayer_FireBullet(), void,
	void* rcx, CBaseCombatWeapon* pWeapon, const FireBulletsInfo_t& info, bool bDoEffects, int nDamageType, int nCustomDamageType)
{
	DEBUG_RETURN(CTFPlayer_FireBullet, rcx, pWeapon, info, bDoEffects, nDamageType, nCustomDamageType);

	auto pLocal = reinterpret_cast<CTFPlayer*>(rcx);
	if (pLocal != H::Entities.GetLocal() || !pWeapon || G::Unload || SDK::CleanScreenshot())
		return CALL_ORIGINAL(rcx, pWeapon, info, bDoEffects, nDamageType, nCustomDamageType);

	auto& sString = nDamageType & DMG_CRITICAL ? Vars::Visuals::Effects::CritTracer.Value : Vars::Visuals::Effects::BulletTracer.Value;
	auto uHash = FNV1A::Hash32(sString.c_str());
	const bool bDefaultEffects = uHash == FNV1A::Hash32Const("Default");
	const bool bNoEffects = uHash == FNV1A::Hash32Const("None");
	const bool bTrackImpact = F::PoseSolver.HasPendingHitscan();
	if (!bTrackImpact)
	{
		if (bDefaultEffects)
			return CALL_ORIGINAL(rcx, pWeapon, info, bDoEffects, nDamageType, nCustomDamageType);
		if (bNoEffects)
			return;
	}

	if (I::GlobalVars->tickcount != iLastTickCount)
	{
		iLastTickCount = I::GlobalVars->tickcount;
		iBullet = 0;
	}
	else
		iBullet++;

	const Vec3 vStart = info.m_vecSrc;
	const Vec3 vEnd = vStart + info.m_vecDirShooting * info.m_flDistance;
	CGameTrace trace = {};
	CTraceFilterHitscan filter(pLocal);
	SDK::Trace(vStart, vEnd, MASK_SHOT | CONTENTS_GRATE, &filter, &trace);

	if (bTrackImpact && trace.fraction < 1.0f)
		F::PoseSolver.BulletImpact(trace.endpos);

	if (bNoEffects)
		return;
	if (bDefaultEffects)
		return CALL_ORIGINAL(rcx, pWeapon, info, bDoEffects, nDamageType, nCustomDamageType);

	int iIndex = I::EngineClient->GetLocalPlayer();
	int iTeam = pLocal->m_iTeamNum();
	int iAttachment = pWeapon->LookupAttachment("muzzle");
	pWeapon->GetAttachment(iAttachment, trace.startpos);

	switch (uHash)
	{
	case FNV1A::Hash32Const("Big nasty"):
		H::Particles.ParticleTracer(iTeam == TF_TEAM_RED ? "bullet_bignasty_tracer01_blue" : "bullet_bignasty_tracer01_red", trace.startpos, trace.endpos, iIndex, iAttachment, true);
		break;
	case FNV1A::Hash32Const("Distortion trail"):
		H::Particles.ParticleTracer("tfc_sniper_distortion_trail", trace.startpos, trace.endpos, iIndex, iAttachment, true);
		break;
	case FNV1A::Hash32Const("Machina"):
		H::Particles.ParticleTracer(iTeam == TF_TEAM_RED ? "dxhr_sniper_rail_red" : "dxhr_sniper_rail_blue", trace.startpos, trace.endpos, iIndex, iAttachment, true);
		break;
	case FNV1A::Hash32Const("Sniper rail"):
		H::Particles.ParticleTracer("dxhr_sniper_rail", trace.startpos, trace.endpos, iIndex, iAttachment, true);
		break;
	case FNV1A::Hash32Const("Short circuit"):
		H::Particles.ParticleTracer(iTeam == TF_TEAM_RED ? "dxhr_lightningball_hit_zap_red" : "dxhr_lightningball_hit_zap_blue", trace.startpos, trace.endpos, iIndex, iAttachment, true);
		break;
	case FNV1A::Hash32Const("C.A.P.P.E.R"):
		H::Particles.ParticleTracer(iTeam == TF_TEAM_RED ? "bullet_tracer_raygun_red" : "bullet_tracer_raygun_blue", trace.startpos, trace.endpos, iIndex, iAttachment, true);
		break;
	case FNV1A::Hash32Const("Merasmus ZAP"):
		H::Particles.ParticleTracer("merasmus_zap", trace.startpos, trace.endpos, iIndex, iAttachment, true);
		break;
	case FNV1A::Hash32Const("Merasmus ZAP 2"):
		H::Particles.ParticleTracer("merasmus_zap_beam02", trace.startpos, trace.endpos, iIndex, iAttachment, true);
		break;
	case FNV1A::Hash32Const("Black ink"):
		H::Particles.ParticleTracer("merasmus_zap_beam01", trace.startpos, trace.endpos, iIndex, iAttachment, true);
		break;
	case FNV1A::Hash32Const("Line"):
	case FNV1A::Hash32Const("Line ignore Z"):
	{
		float flTime = I::GlobalVars->curtime + Vars::Visuals::Line::DrawDuration.Value;
		for (auto& tLine : G::LineStorage)
		{
			if (flTime != tLine.m_flTime)
			{
				G::LineStorage.clear();
				break;
			}
		}

		bool bSpreadFixBullet = F::SpreadFixHitscan.m_iPredictionBullet > -1 && iBullet == F::SpreadFixHitscan.m_iPredictionBullet;
		if (uHash == FNV1A::Hash32Const("Line"))
			G::LineStorage.emplace_back(std::pair<Vec3, Vec3>(trace.startpos, trace.endpos), flTime, bSpreadFixBullet ? Vars::Colors::SpreadFix.Value : Vars::Colors::Line.Value, true);
		else
			G::LineStorage.emplace_back(std::pair<Vec3, Vec3>(trace.startpos, trace.endpos), flTime, bSpreadFixBullet ? Vars::Colors::SpreadFix.Value : Vars::Colors::LineIgnoreZ.Value);

		break;
		SDK::Output("CBaseEntity_FireBullets", std::format("Fired bullet({},{}), m_bPrimaryAttack: {}", iBullet, info.m_iTracerFreq, info.m_bPrimaryAttack).c_str(), Vars::Menu::Theme::Accent.Value);
	}
	case FNV1A::Hash32Const("Beam"):
	{
		BeamInfo_t beamInfo;
		beamInfo.m_nType = 0;
		beamInfo.m_pszModelName = !Vars::Visuals::Beams::Model.Value.empty() ? Vars::Visuals::Beams::Model.Value.c_str() : "sprites/physbeam.vmt";
		beamInfo.m_nModelIndex = -1; // will be set by CreateBeamPoints if its -1
		beamInfo.m_flHaloScale = 0.0f;
		beamInfo.m_flLife = Vars::Visuals::Beams::Life.Value;
		beamInfo.m_flWidth = Vars::Visuals::Beams::Width.Value;
		beamInfo.m_flEndWidth = Vars::Visuals::Beams::EndWidth.Value;
		beamInfo.m_flFadeLength = Vars::Visuals::Beams::FadeLength.Value;
		beamInfo.m_flAmplitude = Vars::Visuals::Beams::Amplitude.Value;
		beamInfo.m_flBrightness = Vars::Visuals::Beams::Brightness.Value;
		beamInfo.m_flSpeed = Vars::Visuals::Beams::Speed.Value;
		beamInfo.m_nStartFrame = 0;
		beamInfo.m_flFrameRate = 0;
		Color_t clr = F::SpreadFixHitscan.m_iPredictionBullet > -1 && iBullet == F::SpreadFixHitscan.m_iPredictionBullet ? Vars::Colors::SpreadFix.Value : Vars::Visuals::Beams::Color.Value;
		beamInfo.m_flRed = clr.r;
		beamInfo.m_flGreen = clr.g;
		beamInfo.m_flBlue = clr.b;
		beamInfo.m_nSegments = Vars::Visuals::Beams::Segments.Value;
		beamInfo.m_bRenderable = true;
		beamInfo.m_nFlags = Vars::Visuals::Beams::Flags.Value;
		beamInfo.m_vecStart = trace.startpos;
		beamInfo.m_vecEnd = trace.endpos;
		SDK::Output("CBaseEntity_FireBullets", std::format("Fired bullet({},{}), m_bPrimaryAttack: {}", iBullet, info.m_iTracerFreq, info.m_bPrimaryAttack).c_str(), Vars::Menu::Theme::Accent.Value);
		if (auto pBeam = I::ViewRenderBeams->CreateBeamPoints(beamInfo))
			I::ViewRenderBeams->DrawBeam(pBeam);

		break;
	}
	default:
		H::Particles.ParticleTracer(sString.c_str(), trace.startpos, trace.endpos, iIndex, iAttachment, true);
	}
}
