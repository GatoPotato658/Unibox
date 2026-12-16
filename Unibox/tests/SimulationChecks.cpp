#include "../src/Features/Simulation/MovementSimulation/MovementHistory.h"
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

int main()
{
	Movement();
	Splash();
	Flight();
	std::printf("%d checks passed: movement, 12000 splash cases, flight incl. 20000 randomized arc cases\n", checks);
}
