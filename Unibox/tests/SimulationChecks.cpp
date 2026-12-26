#include "../src/Features/Simulation/MovementSimulation/MovementHistory.h"
#include "../src/Features/Misc/AirMovement.h"
#include "../src/Features/NavBot/CornerRoute.h"
#include "../src/Features/NavBot/PathFunnel.h"
#include "../src/Features/Aimbot/AimbotGlobal/SpareRules.h"
#include "../src/Features/Aimbot/AimbotProjectile/ProjectileFlight.h"
#include "../src/Features/Aimbot/AimbotProjectile/SplashCandidateSelection.h"

#include <cstdio>
#include <cstdlib>
#include <random>
#include <tuple>

namespace
{
	int checks = 0;

	void Check(bool condition, int line)
	{
		if (!condition)
		{
			std::fprintf(stderr, "failed at line %d after %d checks\n", line, checks);
			std::exit(1);
		}
		++checks;
	}

#define CHECK(condition) Check((condition), __LINE__)

	struct Record
	{
		float m_flEyeYaw;
		int m_iTicks;
		int m_iMode;
		float m_flMaxSpeed = 300.f;
		bool m_bDucked = false;
		bool m_bWall = false;
	};

	float RouteLength(const PathFunnel::Point_t& vStart, const PathFunnel::Point_t& vEnd, const std::vector<PathFunnel::Point_t>& vCrossings)
	{
		float flLength = 0.f;
		auto vPrevious = vStart;
		for (const auto& vPoint : vCrossings)
		{
			flLength += std::hypot(vPoint.x - vPrevious.x, vPoint.y - vPrevious.y);
			vPrevious = vPoint;
		}
		return flLength + std::hypot(vEnd.x - vPrevious.x, vEnd.y - vPrevious.y);
	}

	float SampledShortestRoute(const PathFunnel::Point_t& vStart, const PathFunnel::Point_t& vEnd, const std::vector<PathFunnel::Portal_t>& vPortals)
	{
		constexpr int iSamples = 61;
		std::vector<PathFunnel::Point_t> vPrevious = { vStart };
		std::vector<float> vCost = { 0.f };
		auto Relax = [&](const PathFunnel::Point_t& vPoint)
			{
				float flBest = 1e9f;
				for (size_t i = 0; i < vPrevious.size(); i++)
					flBest = std::min(flBest, vCost[i] + std::hypot(vPoint.x - vPrevious[i].x, vPoint.y - vPrevious[i].y));
				return flBest;
			};
		for (const auto& tPortal : vPortals)
		{
			std::vector<PathFunnel::Point_t> vPoints;
			std::vector<float> vNext;
			for (int i = 0; i < iSamples; i++)
			{
				const float t = float(i) / (iSamples - 1);
				vPoints.push_back({ tPortal.m_vLeft.x + (tPortal.m_vRight.x - tPortal.m_vLeft.x) * t, tPortal.m_vLeft.y + (tPortal.m_vRight.y - tPortal.m_vLeft.y) * t });
				vNext.push_back(Relax(vPoints.back()));
			}
			vPrevious = vPoints;
			vCost = vNext;
		}
		return Relax(vEnd);
	}

	void Funnel()
	{
		using namespace PathFunnel;
		Portal_t tPortal = {};
		CHECK(FindPortal({ { 0, 0 }, { 100, 100 } }, { { 100, 20 }, { 200, 80 } }, 10.f, 2.f, tPortal));
		CHECK(IsSame(tPortal.m_vLeft, { 100, 70 }) && IsSame(tPortal.m_vRight, { 100, 30 }));
		CHECK(FindPortal({ { 0, 0 }, { 100, 100 } }, { { 100, 40 }, { 200, 50 } }, 26.f, 2.f, tPortal));
		CHECK(IsSame(tPortal.m_vLeft, { 100, 45 }) && IsSame(tPortal.m_vRight, { 100, 45 }));
		CHECK(!FindPortal({ { 0, 0 }, { 100, 100 } }, { { 150, 0 }, { 200, 100 } }, 10.f, 2.f, tPortal));
		CHECK(!FindPortal({ { 0, 0 }, { 100, 100 } }, { { 50, 50 }, { 200, 200 } }, 10.f, 2.f, tPortal));
		CHECK(!FindPortal({ { 0, 0 }, { 100, 100 } }, { { 100, 100 }, { 200, 200 } }, 10.f, 2.f, tPortal));

		std::mt19937 tRandom(3);
		auto Range = [&](float flLow, float flHigh) { return flLow + (flHigh - flLow) * float(tRandom() % 10001) / 10000.f; };
		for (int iTrial = 0; iTrial < 400; iTrial++)
		{
			Rect_t tArea = { { 0, 0 }, { Range(60, 400), Range(60, 400) } };
			const Point_t vStart = { Range(tArea.m_vMin.x, tArea.m_vMax.x), Range(tArea.m_vMin.y, tArea.m_vMax.y) };
			std::vector<Portal_t> vPortals;
			const int iCount = 1 + int(tRandom() % 7);
			int iPrevious = 0;
			for (int i = 0; i < iCount; i++)
			{
				const float flWidth = Range(60, 400), flHeight = Range(60, 400);
				int iDirection = int(tRandom() % 3);
				if (iDirection + iPrevious == 3)
					iDirection = 0;
				iPrevious = iDirection;
				Rect_t tNext;
				if (!iDirection)
				{
					const float y = Range(tArea.m_vMin.y - flHeight + 20, tArea.m_vMax.y - 20);
					tNext = { { tArea.m_vMax.x, y }, { tArea.m_vMax.x + flWidth, y + flHeight } };
				}
				else
				{
					const float x = Range(tArea.m_vMin.x - flWidth + 20, tArea.m_vMax.x - 20);
					const float y = iDirection == 1 ? tArea.m_vMax.y : tArea.m_vMin.y - flHeight;
					tNext = { { x, y }, { x + flWidth, y + flHeight } };
				}
				CHECK(FindPortal(tArea, tNext, 10.f, 2.f, tPortal));
				vPortals.push_back(tPortal);
				tArea = tNext;
			}
			const Point_t vEnd = { Range(tArea.m_vMin.x, tArea.m_vMax.x), Range(tArea.m_vMin.y, tArea.m_vMax.y) };
			CHECK(RouteLength(vStart, vEnd, PullTight(vStart, vEnd, vPortals)) <= SampledShortestRoute(vStart, vEnd, vPortals) + 0.1f);
		}
		CHECK(GetRepathRadius(100.f) < 50.f && GetRepathRadius(5000.f) == 240.f);
	}

	void Corners()
	{
		using namespace CornerRoute;
		struct Point_t { float x, y, z; };
		struct Box_t { float x0, y0, x1, y1; };
		constexpr float flHalf = HULL_HALF_WIDTHS[1];
		auto Reach = [&](const std::vector<Box_t>& vWalls)
			{
				return [&](const Point_t& vFrom, const Point_t& vTo)
					{
						const float flLength = PlanarDistance(vFrom, vTo);
						for (float flMoved = 0.f;; flMoved += 0.25f)
						{
							const float t = flLength > 0.f ? std::min(flMoved, flLength) / flLength : 0.f;
							const float x = vFrom.x + (vTo.x - vFrom.x) * t, y = vFrom.y + (vTo.y - vFrom.y) * t;
							for (const auto& tWall : vWalls)
								if (x + flHalf > tWall.x0 && x - flHalf < tWall.x1 && y + flHalf > tWall.y0 && y - flHalf < tWall.y1)
									return std::max(flMoved - 0.25f, 0.f);
							if (flMoved >= flLength)
								return flLength;
						}
					};
			};
		auto Route = [&](Point_t vFrom, const Point_t& vTo, const std::vector<Box_t>& vWalls)
			{
				auto fReach = Reach(vWalls);
				for (int i = 0; i < 6; i++)
				{
					const float flCleared = fReach(vFrom, vTo);
					if (flCleared >= PlanarDistance(vFrom, vTo) - CLEAR_TOLERANCE)
						return true;
					const auto tBypass = FindBypass(vFrom, vTo, flCleared, fReach);
					if (!tBypass.m_bFound)
						return false;
					vFrom = tBypass.m_vPoint;
				}
				return false;
			};
		const std::vector<Box_t> vCorner = { { 100, -500, 300, 0 } };
		for (float y : { 18.f, 10.f, 0.f, -20.f, -40.f })
		{
			CHECK(Reach(vCorner)(Point_t{ 0, y, 0 }, Point_t{ 400, y, 0 }) < 100.f);
			CHECK(Route({ 0, y, 0 }, { 400, y, 0 }, { { 100, -500, 300, 0 } }));
			CHECK(Route({ 0, -y, 0 }, { 400, -y, 0 }, { { 100, 0, 300, 500 } }));
		}
		CHECK(Route({ 0, 20, 0 }, { 300, 20, 0 }, { { 100, -500, 116, 0 }, { 100, 70, 116, 500 } }));
		CHECK(!Route({ 0, 0, 0 }, { 300, 0, 0 }, { { 100, -500, 116, 500 } }));

		auto Fits = [](const Point_t& vPoint) { return vPoint.y >= flHalf; };
		Point_t vTight = { 0, 16, 0 }, vBuried = { 0, -300, 0 };
		CHECK(Settle(vTight, Fits) && vTight.y >= flHalf && vTight.y <= 32.f);
		CHECK(!Settle(vBuried, Fits));

		CHECK(HasPassed(Point_t{ 105, 20, 0 }, Point_t{ 100, 0, 0 }, Point_t{ 1, 0, 0 }));
		CHECK(!HasPassed(Point_t{ 95, 0, 0 }, Point_t{ 100, 0, 0 }, Point_t{ 1, 0, 0 }));
		const Point_t vStraight = StraightenPoint(Point_t{ 0, 0, 0 }, Point_t{ 50, 20, 0 }, Point_t{ 100, 0, 0 });
		CHECK(std::fabs(vStraight.x - 50.f) < 0.01f && std::fabs(vStraight.y) < 0.01f);
	}

	void Movement()
	{
		using namespace MovementHistory;
		DeltaWindow history;
		CHECK(history.Read(5, 0, 7.f) == 7.f);
		history.Push(9.f);
		CHECK(history.Read(5, 0, 7.f) == 9.f);
		for (float t : { 5.f, 4.f, 3.f, 2.f, 1.f })
			history.Push(t);
		CHECK(history.Read(5, 0, 0.f) == 3.f);
		CHECK(history.Read(5, 1, 0.f) == 5.f);
		CHECK(history.Read(1, 0, 0.f) == 1.f);
		CHECK(history.Read(1, 1, 0.f) == 1.f);
		CHECK(history.Read(3, 0, 0.f) == 2.f);
		CHECK(history.Read(3, 1, 0.f) == 3.f);
		CHECK(history.Read(0, 0, 7.f) == 7.f);
		CHECK(history.Read(9, -1, 7.f) == 7.f);
		for (float t : { 0.f, -1.f, INFINITY, NAN })
			history.Push(t);
		CHECK(history.Read(1000, 0, 0.f) == 3.f);
		history = {};
		CHECK(history.Read(5, 1, 7.f) == 7.f);

		const PredictionSettings key = { { true, true, 33, 33 }, 5, 0 };
		for (int i = 0; i < 6; ++i)
		{
			auto other = key;
			switch (i)
			{
			case 0: other.m_tFit.m_bGround = false; break;
			case 1: other.m_tFit.m_bAir = false; break;
			case 2: ++other.m_tFit.m_iGroundSamples; break;
			case 3: ++other.m_tFit.m_iAirSamples; break;
			case 4: --other.m_iDeltaCount; break;
			case 5: ++other.m_iDeltaMode; break;
			}
			CHECK(other != key);
			CHECK((other.m_tFit == key.m_tFit) == (i >= 4));
		}

		for (int mode : { 0, 1 })
		{
			const std::vector<Record> valid = { { -179.f, 1, mode }, { 179.f, 3, mode }, { 173.f, 1, mode }, { 93.f, 1, mode } };
			auto turn = [&](const auto& v) { return ViewTurn(v, v.size(), mode, 8, 12.f); };
			CHECK(turn(valid) == 2.f);
			CHECK(ViewTurn(valid, 1, mode, 8, 12.f) == 0.f);
			const std::vector<Record> shortFit = { { 6, 1, mode }, { 4, 1, mode }, { 2, 1, mode }, { 0, 1, mode }, { -80, 1, mode } };
			CHECK(ViewTurn(shortFit, 3, mode, 8, 12.f) == 2.f);
			CHECK(ViewTurn(valid, valid.size(), 1 - mode, 8, 12.f) == 0.f);
			for (int i = 0; i < 7; ++i)
			{
				auto seq = valid;
				switch (i)
				{
				case 0: seq[2].m_iMode = 1 - mode; break;
				case 1: seq[2].m_bDucked = true; break;
				case 2: seq[2].m_flMaxSpeed = 320.f; break;
				case 3: seq[1].m_iTicks = 9; break;
				case 4: seq[1].m_iTicks = 0; break;
				case 5: seq[1].m_bWall = true; break;
				case 6: seq[2].m_flEyeYaw = NAN; break;
				}
				CHECK(turn(seq) == 0.f);
			}
			auto seq = valid;
			seq[0].m_flEyeYaw = 70.f;
			CHECK(turn(seq) == -12.f);
			seq[0].m_flEyeYaw = 173.5f;
			CHECK(turn(seq) == 0.f);
			seq.clear();
			CHECK(turn(seq) == 0.f);
		}
	}

	struct Candidate
	{
		int index, distance;
		bool seam, blocked, tested, reachable, inRadius;
		bool operator==(const Candidate&) const = default;
	};

	void Splash()
	{
		auto seam = [](const Candidate& c) { return c.seam; };
		auto less = [](const Candidate& a, const Candidate& b)
		{
			return std::tie(a.blocked, a.distance, a.index) < std::tie(b.blocked, b.distance, b.index);
		};
		auto eligible = [](const Candidate& c) { return !c.tested && c.reachable && c.inRadius; };
		std::mt19937 rng(79231);
		for (int round = 0; round < 1000; ++round)
		{
			std::vector<Candidate> pool;
			if (round == 0)
			{
				for (bool isSeam : { false, true })
					for (int i = 0; i < 4; ++i)
						pool.push_back({ int(pool.size()), i, isSeam, false, i == 0, i != 1, i != 2 });
			}
			else
			{
				const int n = int(rng() % 80);
				for (int i = 0; i < n; ++i)
				{
					const auto mask = rng();
					pool.push_back({ i, int(rng() % 10), round % 3 != 0 && bool(mask & 1), bool(mask & 2),
						bool(mask & 4), bool(mask & 8), bool(mask & 16) });
				}
			}

			const bool hasSeams = std::any_of(pool.begin(), pool.end(), seam);
			for (int kind = 0; kind < 3; ++kind)
			{
				auto ranked = pool;
				std::sort(ranked.begin(), ranked.end(), less);
				const auto snapshot = ranked;
				for (std::size_t limit : { 0u, 1u, 3u, 80u })
				{
					std::vector<Candidate> expected;
					std::copy_if(pool.begin(), pool.end(), std::back_inserter(expected), eligible);
					std::stable_sort(expected.begin(), expected.end(), [&](const Candidate& a, const Candidate& b)
					{
						if (kind != 0)
							return less(a, b);
						if (a.seam != b.seam)
							return !a.seam;
						return a.seam && less(a, b);
					});
					std::size_t seen[2] = {};
					std::erase_if(expected, [&](const Candidate& c) { return ++seen[c.seam] > limit; });

					std::size_t probes[2] = {};
					auto probe = [&](const Candidate& c)
					{
						CHECK(probes[c.seam] < limit);
						if (!eligible(c))
							return false;
						++probes[c.seam];
						return true;
					};
					auto out = pool;
					SelectSplashCandidates(out, kind == 2 ? &ranked : nullptr, limit, kind != 0, hasSeams, seam, less, probe);
					CHECK(out == expected);
					CHECK(ranked == snapshot);
					if (round == 0 && limit == 1)
						CHECK(out.size() == 2 && out.front().index == 3 && out.back().index == 7);
				}
			}
		}
	}

	struct Vec
	{
		float x, y, z;
	};

	void Flight()
	{
		using namespace ProjectileFlight;
		float pitch = 0.f, time = 0.f;
		CHECK(Angle(0.25, 0., 1000., 800., false, pitch, time));
		CHECK(std::abs(pitch - 0.0001000000) < 1e-10);
		CHECK(std::abs(time - 0.00025) < 1e-10);

		for (double height : { -0.0001, 0.0001 })
		{
			CHECK(Angle(0., height, 1000., 800., false, pitch, time));
			CHECK(std::abs(time - 1e-7) < 1e-13 && pitch * height > 0.);
		}
		CHECK(Angle(1e-5, 1., 3., 1., true, pitch, time));
		CHECK(std::abs(time - (3. + std::sqrt(7.))) < 1e-6);
		CHECK(!Angle(1., NAN, 1., 1., false, pitch, time));
		CHECK(!Angle(1., 0., 0., 1., false, pitch, time));
		CHECK(!Angle(1., 0., 1., INFINITY, false, pitch, time));

		Vec direction = {};
		for (float d : { 3.99f, 3.99999f, 4.f, 4.00001f })
		{
			float roots[2] = {};
			for (bool lob : { false, true })
			{
				CHECK(Launch(Vec{ d, 0.f, 0.f }, 4., {}, 4., lob, direction, time, 0.) == (d <= 4.f));
				if (d <= 4.f)
				{
					roots[lob] = time;
					CHECK(std::abs(4. * direction.x * time - d) < 1e-6);
					CHECK(std::abs(4. * direction.z * time - 2. * time * time) < 1e-6);
				}
			}
			if (d <= 4.f)
				CHECK(d == 4.f ? roots[0] == roots[1] : roots[0] < roots[1]);

			for (bool lob : { false, true })
			{
				CHECK(Launch(Vec{ 3.f, d, 0.f }, 4., { 5.f, 0.f, 0.f }, 0., lob, direction, time, 0.) == (d <= 4.f));
				if (d <= 4.f)
				{
					double oracle = (15. + (lob ? 3. : -3.) * std::sqrt(16. - double(d) * d)) / 9.;
					CHECK(std::abs(time - oracle) < 1e-6);
				}
			}
		}
		CHECK(Launch(Vec{ 6.f, 0.f, 0.f }, 1., {}, 0., false, direction, time, 0.) && time == 6.f);
		CHECK(!Launch(Vec{ 6.001f, 0.f, 0.f }, 1., {}, 0., false, direction, time, 0.));
		CHECK(Launch(Vec{ 12.f, 0.f, 0.f }, 1., { 1.f, 0.f, 0.f }, 0., false, direction, time, 0.) && time == 6.f);
		CHECK(Launch(Vec{ 0.f, 0.f, 0.f }, 3., {}, 1., true, direction, time, 0.) && time == 6.f);
		CHECK(!Launch(Vec{ 0.f, 0.f, 0.f }, 3., {}, 1., false, direction, time, 0.));
		CHECK(!Launch(Vec{ NAN, 0.f, 0.f }, 1., {}, 1., false, direction, time, 0.));
		CHECK(!Launch(Vec{ 0.f, 1.f, 0.f }, 1., {}, 1., false, direction, time, INFINITY));
		CHECK(Launch(Vec{ 4.f, 0.f, 0.f }, 3., {}, 0., false, direction, time, 0.1));
		CHECK(std::abs(time - std::expm1(0.4) / 0.3) < 1e-6);

		std::mt19937 rng(10837);
		std::uniform_real_distribution<float> range(0.01f, 10.f);
		for (int i = 0; i < 10000; ++i)
		{
			const double x = range(rng), z = range(rng) - 5., speed = range(rng), gravity = range(rng);
			const double peak = speed * speed / (2. * gravity) - gravity * x * x / (2. * speed * speed);
			for (bool lob : { false, true })
			{
				CHECK(Angle(x, z, speed, gravity, lob, pitch, time) == (z <= peak));
				if (z > peak)
					continue;
				const double distance = speed * time;
				CHECK(std::abs(distance * std::cos(double(pitch)) - x) <= 2e-6 * (1. + distance));
				CHECK(std::abs(distance * std::sin(double(pitch)) - 0.5 * gravity * time * time - z) <= 2e-6 * (1. + distance));
			}
		}
	}
}

void LocalTurn()
{
	const std::vector<Record> mixed = { { -178.f, 1, 0 }, { 178.f, 1, 1 }, { 174.f, 1, 0 } };
	CHECK(MovementHistory::LocalViewTurn(mixed, 12.f) == 4.f);
	const std::vector<Record> window = { { 8.f, 1, 1 }, { 6.f, 1, 1 }, { 4.f, 1, 1 }, { 2.f, 1, 1 }, { 0.f, 1, 1 }, { -80.f, 1, 1 } };
	CHECK(MovementHistory::LocalViewTurn(window, 12.f) == 2.f);
	const std::vector<Record> snap = { { 90.f, 1, 0 }, { 0.f, 1, 0 }, { -90.f, 1, 0 } };
	CHECK(MovementHistory::LocalViewTurn(snap, 12.f) == 12.f);
	const std::vector<Record> still = { { 10.2f, 1, 0 }, { 10.f, 1, 0 }, { 10.f, 1, 0 } };
	CHECK(MovementHistory::LocalViewTurn(still, 12.f) == 0.f);
	const std::vector<Record> brief = { { 20.f, 1, 0 }, { 10.f, 1, 0 } };
	CHECK(MovementHistory::LocalViewTurn(brief, 12.f) == 0.f);
}

float SpeedAfterAirMove(float flSpeed, float flForward, float flSide, float flViewYaw, float flAirCap)
{
	constexpr float flRadians = 0.017453292f, flMaxSpeed = 300.f, flAccel = 45.f;
	const float flYaw = flViewYaw * flRadians;
	float flX = std::cos(flYaw) * flForward + std::sin(flYaw) * flSide;
	float flY = std::sin(flYaw) * flForward - std::cos(flYaw) * flSide;
	const float flWish = std::hypot(flX, flY);
	if (flWish == 0.f)
		return flSpeed;
	flX /= flWish, flY /= flWish;
	const float flAdd = std::fmin(std::fmin(flWish, flMaxSpeed), flAirCap) - flSpeed * flX;
	if (flAdd <= 0.f)
		return flSpeed;
	const float flGain = std::fmin(flAccel, flAdd);
	return std::hypot(flSpeed + flGain * flX, flGain * flY);
}

void Bunnyhop()
{
	using namespace AirMovement;
	CHECK(KeepJump({ true, false, false, true, false }));
	CHECK(!KeepJump({ false, false, false, true, false }));
	CHECK(!KeepJump({ true, false, false, false, false }));
	CHECK(KeepJump({ false, true, true, false, false }));
	CHECK(!KeepJump({ false, true, false, false, false }));
	CHECK(!KeepJump({ false, true, true, false, true }));

	for (float flCap : { 15.f, 30.f, 90.f })
	{
		for (float flSpeed : { 100.f, 300.f, 900.f })
		{
			const Move_t tMove = Strafe(flSpeed, 0.f, 0.f, 37.f, 45.f, flCap, 0.f);
			const float flBest = SpeedAfterAirMove(flSpeed, tMove.m_flForward, tMove.m_flSide, 37.f, flCap);
			CHECK(flBest > flSpeed);
			for (int iDegrees = 0; iDegrees < 360; ++iDegrees)
			{
				const float flAngle = iDegrees * 0.017453292f;
				CHECK(SpeedAfterAirMove(flSpeed, 450.f * std::cos(flAngle), 450.f * std::sin(flAngle), 0.f, flCap) <= flBest + 0.01f);
			}
		}
	}
}

void SparePredicates()
{
	using namespace SpareRules;
	CHECK(IsSpycrab(true, true, true, -89.f));
	CHECK(IsSpycrab(true, true, true, 271.f));
	CHECK(!IsSpycrab(true, true, true, 89.f));
	CHECK(!IsSpycrab(true, false, true, -89.f));
	CHECK(!IsSpycrab(true, true, false, -89.f));
	CHECK(IsNoob(2, 5));
	CHECK(!IsNoob(3, 5));
	CHECK(!IsNoob(0, 4));
	CHECK(IsBackTurned(0.f, -100.f, 0.f));
	CHECK(!IsBackTurned(0.f, 100.f, 0.f));
	CHECK(IsBackTurned(90.f, 0.f, -100.f));
}

void SpareActivity()
{
	using namespace SpareRules;
	Activity tStill;
	for (int i = 0; i <= 160; i++)
		Observe(tStill, i * 0.1f, { 0.f, 0.f, 0.f }, { 0.f, 0.f }, false, false);
	CHECK(IsAfk(tStill, 16.f));
	CHECK(!IsAfk(tStill, 20.f));
	Observe(tStill, 16.1f, { 0.f, 0.f, 0.f }, { 0.f, 10.f }, false, false);
	CHECK(!IsAfk(tStill, 16.1f));

	Activity tCrouch;
	for (int i = 0; i < 10; i++)
		Observe(tCrouch, i * 0.25f, { 0.f, 0.f, 0.f }, { 0.f, 0.f }, i % 2 == 1, false);
	CHECK(IsCrouchSpamming(tCrouch, 2.25f));
	CHECK(!IsCrouchSpamming(tCrouch, 4.f));

	Activity tHoovy;
	Observe(tHoovy, 0.f, { 0.f, 0.f, 0.f }, { 0.f, 0.f }, false, true);
	CHECK(!tHoovy.m_bHoovy);
	Observe(tHoovy, 0.1f, { 0.f, 0.f, 0.f }, { 0.f, 0.f }, true, true);
	CHECK(tHoovy.m_bHoovy);
	Observe(tHoovy, 0.2f, { 0.f, 0.f, 0.f }, { 0.f, 0.f }, false, true);
	CHECK(tHoovy.m_bHoovy);
	Observe(tHoovy, 0.3f, { 0.f, 0.f, 0.f }, { 0.f, 0.f }, false, false);
	CHECK(!tHoovy.m_bHoovy);
}

int main()
{
	Funnel();
	SparePredicates();
	SpareActivity();
	Corners();
	Movement();
	Bunnyhop();
	LocalTurn();
	Splash();
	Flight();
	std::printf("%d checks passed: movement, 12000 splash cases, flight incl. 20000 randomized arc cases\n", checks);
}
