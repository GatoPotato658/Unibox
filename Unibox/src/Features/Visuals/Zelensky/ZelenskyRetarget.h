#pragma once

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdint>
#include <cstring>
#include <limits>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace ZelenskyRetarget
{
	inline constexpr char UBXM_MAGIC[4] = { 'U', 'B', 'X', 'M' };
	inline constexpr std::uint32_t UBXM_VERSION = 1;
	inline constexpr std::uint32_t UBXM_MAX_BONES = 256;
	inline constexpr std::uint32_t UBXM_MAX_MATERIALS = 256;
	inline constexpr std::uint32_t UBXM_MAX_SUBMESHES = 512;
	inline constexpr std::uint32_t UBXM_MAX_VERTICES = 500000;
	inline constexpr std::uint32_t UBXM_MAX_INDICES = 1500000;
	inline constexpr std::uint32_t UBXM_MAX_PALETTE = 72;
	inline constexpr std::uint32_t UBXM_MAX_IMAGE_BYTES = 32 * 1024 * 1024;
	inline constexpr std::size_t UBXM_MAX_FILE_BYTES = 128 * 1024 * 1024;

	inline constexpr std::uint32_t MAT_FLAG_ALPHATEST = 1u << 0;
	inline constexpr std::uint32_t MAT_FLAG_TWOSIDED = 1u << 1;
	inline constexpr std::uint32_t MAT_FLAG_HAS_NORMAL = 1u << 2;

	struct Vec3f
	{
		float x = 0.f, y = 0.f, z = 0.f;

		Vec3f operator+(const Vec3f& o) const { return { x + o.x, y + o.y, z + o.z }; }
		Vec3f operator-(const Vec3f& o) const { return { x - o.x, y - o.y, z - o.z }; }
		Vec3f operator*(float s) const { return { x * s, y * s, z * s }; }
		Vec3f& operator+=(const Vec3f& o) { x += o.x; y += o.y; z += o.z; return *this; }
	};

	inline float Dot(const Vec3f& a, const Vec3f& b)
	{
		return a.x * b.x + a.y * b.y + a.z * b.z;
	}

	inline Vec3f Cross(const Vec3f& a, const Vec3f& b)
	{
		return {
			a.y * b.z - a.z * b.y,
			a.z * b.x - a.x * b.z,
			a.x * b.y - a.y * b.x
		};
	}

	inline float LengthSq(const Vec3f& v)
	{
		return Dot(v, v);
	}

	inline float Length(const Vec3f& v)
	{
		return std::sqrt(LengthSq(v));
	}

	inline Vec3f Normalize(const Vec3f& v, const Vec3f& fallback = { 0.f, 0.f, 1.f })
	{
		const float l = Length(v);
		if (l > 1e-6f && std::isfinite(l))
			return v * (1.f / l);
		return fallback;
	}

	inline bool IsFinite(const Vec3f& v)
	{
		return std::isfinite(v.x) && std::isfinite(v.y) && std::isfinite(v.z);
	}

	struct Quatf
	{
		float x = 0.f, y = 0.f, z = 0.f, w = 1.f;
	};

	inline Quatf QuatNormalize(const Quatf& q)
	{
		const float l = std::sqrt(q.x * q.x + q.y * q.y + q.z * q.z + q.w * q.w);
		if (l > 1e-6f && std::isfinite(l))
			return { q.x / l, q.y / l, q.z / l, q.w / l };
		return { 0.f, 0.f, 0.f, 1.f };
	}

	inline Quatf QuatMul(const Quatf& a, const Quatf& b)
	{
		return {
			a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y,
			a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
			a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w,
			a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z
		};
	}

	inline Quatf QuatConj(const Quatf& q)
	{
		return { -q.x, -q.y, -q.z, q.w };
	}

	inline Quatf QuatFromAxisAngle(const Vec3f& axis, float angleRad)
	{
		const Vec3f n = Normalize(axis, { 0.f, 0.f, 1.f });
		const float h = angleRad * 0.5f;
		const float s = std::sin(h);
		return QuatNormalize({ n.x * s, n.y * s, n.z * s, std::cos(h) });
	}

	inline Quatf QuatFromTwoVectors(const Vec3f& fromRaw, const Vec3f& toRaw)
	{
		const Vec3f from = Normalize(fromRaw);
		const Vec3f to = Normalize(toRaw);
		const float d = Dot(from, to);
		if (d >= 0.99999f)
			return { 0.f, 0.f, 0.f, 1.f };
		if (d <= -0.99999f)
		{
			Vec3f axis = Cross({ 1.f, 0.f, 0.f }, from);
			if (LengthSq(axis) < 1e-6f)
				axis = Cross({ 0.f, 1.f, 0.f }, from);
			return QuatFromAxisAngle(axis, 3.14159265f);
		}
		const Vec3f c = Cross(from, to);
		return QuatNormalize({ c.x, c.y, c.z, 1.f + d });
	}

	inline Quatf QuatSlerp(const Quatf& aRaw, const Quatf& bRaw, float t)
	{
		Quatf a = QuatNormalize(aRaw);
		Quatf b = QuatNormalize(bRaw);
		float cosHalf = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
		if (cosHalf < 0.f)
		{
			cosHalf = -cosHalf;
			b = { -b.x, -b.y, -b.z, -b.w };
		}
		if (cosHalf > 0.9995f)
		{
			return QuatNormalize({
				a.x + (b.x - a.x) * t,
				a.y + (b.y - a.y) * t,
				a.z + (b.z - a.z) * t,
				a.w + (b.w - a.w) * t
			});
		}
		const float halfTheta = std::acos(std::clamp(cosHalf, -1.f, 1.f));
		const float sinHalf = std::sin(halfTheta);
		const float wa = std::sin((1.f - t) * halfTheta) / sinHalf;
		const float wb = std::sin(t * halfTheta) / sinHalf;
		return QuatNormalize({
			a.x * wa + b.x * wb,
			a.y * wa + b.y * wb,
			a.z * wa + b.z * wb,
			a.w * wa + b.w * wb
		});
	}

	inline Vec3f QuatRotate(const Quatf& q, const Vec3f& v)
	{
		const Vec3f qv = { q.x, q.y, q.z };
		const Vec3f t = Cross(qv, v) * 2.f;
		return v + t * q.w + Cross(qv, t);
	}

	struct Mat3x4
	{
		float m[3][4] = {
			{ 1.f, 0.f, 0.f, 0.f },
			{ 0.f, 1.f, 0.f, 0.f },
			{ 0.f, 0.f, 1.f, 0.f }
		};

		Vec3f Origin() const { return { m[0][3], m[1][3], m[2][3] }; }
		void SetOrigin(const Vec3f& v) { m[0][3] = v.x; m[1][3] = v.y; m[2][3] = v.z; }
	};

	inline bool IsFinite(const Mat3x4& a)
	{
		for (int r = 0; r < 3; ++r)
			for (int c = 0; c < 4; ++c)
				if (!std::isfinite(a.m[r][c]))
					return false;
		return true;
	}

	inline Mat3x4 MatIdentity()
	{
		return Mat3x4{};
	}

	inline Mat3x4 MatMul(const Mat3x4& a, const Mat3x4& b)
	{
		Mat3x4 out;
		for (int r = 0; r < 3; ++r)
		{
			out.m[r][0] = a.m[r][0] * b.m[0][0] + a.m[r][1] * b.m[1][0] + a.m[r][2] * b.m[2][0];
			out.m[r][1] = a.m[r][0] * b.m[0][1] + a.m[r][1] * b.m[1][1] + a.m[r][2] * b.m[2][1];
			out.m[r][2] = a.m[r][0] * b.m[0][2] + a.m[r][1] * b.m[1][2] + a.m[r][2] * b.m[2][2];
			out.m[r][3] = a.m[r][0] * b.m[0][3] + a.m[r][1] * b.m[1][3] + a.m[r][2] * b.m[2][3] + a.m[r][3];
		}
		return out;
	}

	inline Mat3x4 MatInvertRigid(const Mat3x4& a)
	{
		Mat3x4 out;
		// Transpose upper-left 3x3
		out.m[0][0] = a.m[0][0]; out.m[0][1] = a.m[1][0]; out.m[0][2] = a.m[2][0];
		out.m[1][0] = a.m[0][1]; out.m[1][1] = a.m[1][1]; out.m[1][2] = a.m[2][1];
		out.m[2][0] = a.m[0][2]; out.m[2][1] = a.m[1][2]; out.m[2][2] = a.m[2][2];
		const float tx = a.m[0][3], ty = a.m[1][3], tz = a.m[2][3];
		out.m[0][3] = -(out.m[0][0] * tx + out.m[0][1] * ty + out.m[0][2] * tz);
		out.m[1][3] = -(out.m[1][0] * tx + out.m[1][1] * ty + out.m[1][2] * tz);
		out.m[2][3] = -(out.m[2][0] * tx + out.m[2][1] * ty + out.m[2][2] * tz);
		return out;
	}

	inline Vec3f MatTransformPoint(const Mat3x4& a, const Vec3f& v)
	{
		return {
			a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z + a.m[0][3],
			a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z + a.m[1][3],
			a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z + a.m[2][3]
		};
	}

	inline Vec3f MatTransformDir(const Mat3x4& a, const Vec3f& v)
	{
		return {
			a.m[0][0] * v.x + a.m[0][1] * v.y + a.m[0][2] * v.z,
			a.m[1][0] * v.x + a.m[1][1] * v.y + a.m[1][2] * v.z,
			a.m[2][0] * v.x + a.m[2][1] * v.y + a.m[2][2] * v.z
		};
	}

	inline Quatf MatToQuat(const Mat3x4& a)
	{
		// Orthonormalize columns first to guard against TF2 bone scaling
		const Vec3f c0 = Normalize({ a.m[0][0], a.m[1][0], a.m[2][0] }, { 1.f, 0.f, 0.f });
		const Vec3f c1Raw = { a.m[0][1], a.m[1][1], a.m[2][1] };
		const Vec3f c1 = Normalize(c1Raw - c0 * Dot(c0, c1Raw), { 0.f, 1.f, 0.f });
		const Vec3f c2 = Normalize(Cross(c0, c1), { 0.f, 0.f, 1.f });

		const float m00 = c0.x, m01 = c1.x, m02 = c2.x;
		const float m10 = c0.y, m11 = c1.y, m12 = c2.y;
		const float m20 = c0.z, m21 = c1.z, m22 = c2.z;

		Quatf q;
		const float tr = m00 + m11 + m22;
		if (tr > 0.f)
		{
			const float s = std::sqrt(tr + 1.f) * 2.f;
			q.w = 0.25f * s;
			q.x = (m21 - m12) / s;
			q.y = (m02 - m20) / s;
			q.z = (m10 - m01) / s;
		}
		else if (m00 > m11 && m00 > m22)
		{
			const float s = std::sqrt(1.f + m00 - m11 - m22) * 2.f;
			q.w = (m21 - m12) / s;
			q.x = 0.25f * s;
			q.y = (m01 + m10) / s;
			q.z = (m02 + m20) / s;
		}
		else if (m11 > m22)
		{
			const float s = std::sqrt(1.f + m11 - m00 - m22) * 2.f;
			q.w = (m02 - m20) / s;
			q.x = (m01 + m10) / s;
			q.y = 0.25f * s;
			q.z = (m12 + m21) / s;
		}
		else
		{
			const float s = std::sqrt(1.f + m22 - m00 - m11) * 2.f;
			q.w = (m10 - m01) / s;
			q.x = (m02 + m20) / s;
			q.y = (m12 + m21) / s;
			q.z = 0.25f * s;
		}
		return QuatNormalize(q);
	}

	inline Mat3x4 QuatPosToMat(const Quatf& qRaw, const Vec3f& pos)
	{
		const Quatf q = QuatNormalize(qRaw);
		const float xx = q.x * q.x, yy = q.y * q.y, zz = q.z * q.z;
		const float xy = q.x * q.y, xz = q.x * q.z, yz = q.y * q.z;
		const float wx = q.w * q.x, wy = q.w * q.y, wz = q.w * q.z;

		Mat3x4 out;
		out.m[0][0] = 1.f - 2.f * (yy + zz);
		out.m[0][1] = 2.f * (xy - wz);
		out.m[0][2] = 2.f * (xz + wy);
		out.m[0][3] = pos.x;

		out.m[1][0] = 2.f * (xy + wz);
		out.m[1][1] = 1.f - 2.f * (xx + zz);
		out.m[1][2] = 2.f * (yz - wx);
		out.m[1][3] = pos.y;

		out.m[2][0] = 2.f * (xz - wy);
		out.m[2][1] = 2.f * (yz + wx);
		out.m[2][2] = 1.f - 2.f * (xx + yy);
		out.m[2][3] = pos.z;
		return out;
	}

	// Decompose q into twist (around unit `axis`) and swing so q = swing * twist.
	inline void SwingTwistDecompose(const Quatf& qRaw, const Vec3f& axisRaw, Quatf& outSwing, Quatf& outTwist)
	{
		const Quatf q = QuatNormalize(qRaw);
		const Vec3f axis = Normalize(axisRaw);
		const Vec3f p = axis * Dot({ q.x, q.y, q.z }, axis);
		const float lenSq = LengthSq(p) + q.w * q.w;
		if (lenSq < 1e-8f)
		{
			outTwist = { 0.f, 0.f, 0.f, 1.f };
			outSwing = q;
			return;
		}
		outTwist = QuatNormalize({ p.x, p.y, p.z, q.w });
		outSwing = QuatNormalize(QuatMul(q, QuatConj(outTwist)));
	}

	// Exact analytical 2-bone IK solver (law of cosines).
	// Adjusts `upperPos -> midPos -> endPos` toward `targetEndPos` while preserving bone lengths
	// and aiming the hinge plane toward `poleHintPos`.
	struct TwoBoneIKResult
	{
		Quatf upperRot = {};
		Quatf lowerRot = {};
		Vec3f midPos = {};
		Vec3f endPos = {};
	};

	inline TwoBoneIKResult SolveTwoBoneIK(
		const Vec3f& rootPos,
		const Vec3f& bindMidPos,
		const Vec3f& bindEndPos,
		const Quatf& bindUpperRot,
		const Quatf& bindLowerRot,
		const Vec3f& targetEndPos,
		const Vec3f& poleHintPos)
	{
		TwoBoneIKResult res;
		res.upperRot = bindUpperRot;
		res.lowerRot = bindLowerRot;
		res.midPos = bindMidPos;
		res.endPos = bindEndPos;

		const float len1 = Length(bindMidPos - rootPos);
		const float len2 = Length(bindEndPos - bindMidPos);
		if (len1 < 1e-3f || len2 < 1e-3f)
			return res;

		Vec3f toTarget = targetEndPos - rootPos;
		float dist = Length(toTarget);
		if (dist < 1e-3f)
			return res;

		const float maxReach = (len1 + len2) * 0.999f;
		const float minReach = std::max(0.01f, std::fabs(len1 - len2) * 1.01f);
		const float clampedDist = std::clamp(dist, minReach, maxReach);
		const Vec3f dir = toTarget * (1.f / dist);

		// Compute desired bend-plane normal using poleHintPos
		Vec3f poleVec = poleHintPos - rootPos;
		Vec3f poleOrtho = poleVec - dir * Dot(poleVec, dir);
		if (LengthSq(poleOrtho) < 1e-6f)
		{
			// Fallback perpendicular to current bind mid vector
			const Vec3f bindMidVec = bindMidPos - rootPos;
			poleOrtho = bindMidVec - dir * Dot(bindMidVec, dir);
			if (LengthSq(poleOrtho) < 1e-6f)
				poleOrtho = Cross(dir, { 0.f, 1.f, 0.f });
		}
		const Vec3f bendDir = Normalize(poleOrtho);

		// Law of cosines for upper-bone angle relative to target line
		const float cosAlpha = std::clamp(
			(len1 * len1 + clampedDist * clampedDist - len2 * len2) / (2.f * len1 * clampedDist),
			-1.f, 1.f);
		const float sinAlpha = std::sqrt(std::max(0.f, 1.f - cosAlpha * cosAlpha));

		const Vec3f solvedMid = rootPos + (dir * cosAlpha + bendDir * sinAlpha) * len1;
		const Vec3f solvedEnd = solvedMid + Normalize(targetEndPos - solvedMid, dir) * len2;

		// Build delta rotations from bind bone vectors to solved bone vectors
		const Vec3f bindU = bindMidPos - rootPos;
		const Vec3f solvedU = solvedMid - rootPos;
		const Quatf deltaU = QuatFromTwoVectors(bindU, solvedU);
		res.upperRot = QuatNormalize(QuatMul(deltaU, bindUpperRot));

		const Vec3f bindLAfterU = QuatRotate(deltaU, bindEndPos - bindMidPos);
		const Vec3f solvedL = solvedEnd - solvedMid;
		const Quatf deltaL = QuatFromTwoVectors(bindLAfterU, solvedL);
		res.lowerRot = QuatNormalize(QuatMul(deltaL, QuatMul(deltaU, bindLowerRot)));

		res.midPos = solvedMid;
		res.endPos = solvedEnd;
		return res;
	}

	// ---- UBXM Binary Model Container ----

#pragma pack(push, 1)
	struct UBXMHeader
	{
		char magic[4];
		std::uint32_t version;
		std::uint32_t boneCount;
		std::uint32_t materialCount;
		std::uint32_t submeshCount;
		std::uint32_t vertexCount;
		std::uint32_t indexCount;
		float targetHeight;
	};

	struct UBXMVertex
	{
		float pos[3];
		float normal[3];
		float tangent[4];
		float uv[2];
		float weights[4];
		std::uint8_t indices[4];
	};
#pragma pack(pop)

	static_assert(sizeof(UBXMHeader) == 32);
	static_assert(sizeof(UBXMVertex) == 68);

	struct UBXMBone
	{
		std::string name;
		int parent = -1;
		Mat3x4 bindWorld;
		Mat3x4 invBind;
		Mat3x4 bindLocal;
		Quatf bindWorldRot;
		Vec3f bindWorldPos;
	};

	struct UBXMMaterial
	{
		std::string name;
		std::uint32_t flags = 0;
		float alphaCutoff = 0.f;
		float specular = 0.12f;
		std::vector<std::uint8_t> diffuseBytes;
		std::vector<std::uint8_t> normalBytes;
	};

	struct UBXMSubmesh
	{
		std::uint32_t materialIndex = 0;
		std::uint32_t indexOffset = 0;
		std::uint32_t indexCount = 0;
		std::vector<std::uint16_t> palette;
	};

	struct UBXMModel
	{
		float targetHeight = 76.f;
		std::vector<UBXMBone> bones;
		std::unordered_map<std::string, int> boneIndexByName;
		std::vector<UBXMMaterial> materials;
		std::vector<UBXMSubmesh> submeshes;
		std::vector<UBXMVertex> vertices;
		std::vector<std::uint32_t> indices;

		int FindBone(const char* name) const
		{
			auto it = boneIndexByName.find(name);
			return it == boneIndexByName.end() ? -1 : it->second;
		}
	};

	inline bool ReadBytes(const std::uint8_t* data, std::size_t size, std::size_t& cursor, void* dst, std::size_t n)
	{
		if (n > size - cursor)
			return false;
		if (n > 0)
			std::memcpy(dst, data + cursor, n);
		cursor += n;
		return true;
	}

	inline bool ParseUBXM(const std::uint8_t* data, std::size_t size, UBXMModel& out, std::string* pError = nullptr)
	{
		out = {};
		auto Fail = [&](const char* msg) -> bool {
			if (pError)
				*pError = msg;
			return false;
		};

		if (!data || size < sizeof(UBXMHeader) || size > UBXM_MAX_FILE_BYTES)
			return Fail("Invalid UBXM buffer size");

		std::size_t cursor = 0;
		UBXMHeader hdr = {};
		if (!ReadBytes(data, size, cursor, &hdr, sizeof(hdr)))
			return Fail("Failed to read UBXM header");

		if (std::memcmp(hdr.magic, UBXM_MAGIC, 4) != 0)
			return Fail("Invalid UBXM magic");
		if (hdr.version != UBXM_VERSION)
			return Fail("Unsupported UBXM version");
		if (hdr.boneCount == 0 || hdr.boneCount > UBXM_MAX_BONES)
			return Fail("Invalid UBXM bone count");
		if (hdr.materialCount == 0 || hdr.materialCount > UBXM_MAX_MATERIALS)
			return Fail("Invalid UBXM material count");
		if (hdr.submeshCount == 0 || hdr.submeshCount > UBXM_MAX_SUBMESHES)
			return Fail("Invalid UBXM submesh count");
		if (hdr.vertexCount == 0 || hdr.vertexCount > UBXM_MAX_VERTICES)
			return Fail("Invalid UBXM vertex count");
		if (hdr.indexCount < 3 || hdr.indexCount > UBXM_MAX_INDICES || (hdr.indexCount % 3) != 0)
			return Fail("Invalid UBXM index count");
		if (!std::isfinite(hdr.targetHeight) || hdr.targetHeight <= 1.f || hdr.targetHeight > 500.f)
			return Fail("Invalid UBXM target height");

		out.targetHeight = hdr.targetHeight;
		out.bones.resize(hdr.boneCount);
		out.boneIndexByName.reserve(hdr.boneCount);

		for (std::uint32_t i = 0; i < hdr.boneCount; ++i)
		{
			char nameBuf[64] = {};
			std::int32_t parent = -1;
			float bindW[12] = {}, invB[12] = {};
			if (!ReadBytes(data, size, cursor, nameBuf, 64)
				|| !ReadBytes(data, size, cursor, &parent, sizeof(parent))
				|| !ReadBytes(data, size, cursor, bindW, sizeof(bindW))
				|| !ReadBytes(data, size, cursor, invB, sizeof(invB)))
				return Fail("Truncated UBXM bone entry");

			nameBuf[63] = '\0';
			if (parent < -1 || parent >= static_cast<int>(i))
				return Fail("UBXM bones are not topologically sorted");

			UBXMBone& b = out.bones[i];
			b.name = nameBuf;
			b.parent = parent;
			std::memcpy(b.bindWorld.m, bindW, sizeof(bindW));
			std::memcpy(b.invBind.m, invB, sizeof(invB));
			if (!IsFinite(b.bindWorld) || !IsFinite(b.invBind))
				return Fail("Non-finite UBXM bone matrix");

			b.bindWorldRot = MatToQuat(b.bindWorld);
			b.bindWorldPos = b.bindWorld.Origin();
			b.bindLocal = parent < 0 ? b.bindWorld : MatMul(out.bones[parent].invBind, b.bindWorld);
			out.boneIndexByName[b.name] = static_cast<int>(i);
		}

		out.materials.resize(hdr.materialCount);
		for (std::uint32_t i = 0; i < hdr.materialCount; ++i)
		{
			char nameBuf[64] = {};
			std::uint32_t flags = 0, diffLen = 0, normLen = 0;
			float alphaCutoff = 0.f, spec = 0.f;
			if (!ReadBytes(data, size, cursor, nameBuf, 64)
				|| !ReadBytes(data, size, cursor, &flags, sizeof(flags))
				|| !ReadBytes(data, size, cursor, &alphaCutoff, sizeof(alphaCutoff))
				|| !ReadBytes(data, size, cursor, &spec, sizeof(spec))
				|| !ReadBytes(data, size, cursor, &diffLen, sizeof(diffLen))
				|| !ReadBytes(data, size, cursor, &normLen, sizeof(normLen)))
				return Fail("Truncated UBXM material entry");

			if (diffLen > UBXM_MAX_IMAGE_BYTES || normLen > UBXM_MAX_IMAGE_BYTES)
				return Fail("UBXM texture exceeds limit");

			nameBuf[63] = '\0';
			UBXMMaterial& mat = out.materials[i];
			mat.name = nameBuf;
			mat.flags = flags;
			mat.alphaCutoff = std::clamp(alphaCutoff, 0.f, 1.f);
			mat.specular = std::isfinite(spec) ? std::clamp(spec, 0.f, 2.f) : 0.12f;
			mat.diffuseBytes.resize(diffLen);
			mat.normalBytes.resize(normLen);
			if (!ReadBytes(data, size, cursor, mat.diffuseBytes.data(), diffLen)
				|| !ReadBytes(data, size, cursor, mat.normalBytes.data(), normLen))
				return Fail("Truncated UBXM texture payload");
		}

		out.submeshes.resize(hdr.submeshCount);
		for (std::uint32_t i = 0; i < hdr.submeshCount; ++i)
		{
			std::uint32_t matIdx = 0, idxOff = 0, idxCnt = 0, palCnt = 0;
			if (!ReadBytes(data, size, cursor, &matIdx, sizeof(matIdx))
				|| !ReadBytes(data, size, cursor, &idxOff, sizeof(idxOff))
				|| !ReadBytes(data, size, cursor, &idxCnt, sizeof(idxCnt))
				|| !ReadBytes(data, size, cursor, &palCnt, sizeof(palCnt)))
				return Fail("Truncated UBXM submesh entry");

			if (matIdx >= hdr.materialCount)
				return Fail("Invalid UBXM submesh material index");
			if (idxOff > hdr.indexCount || idxCnt > hdr.indexCount - idxOff || (idxCnt % 3) != 0)
				return Fail("Invalid UBXM submesh index range");
			if (palCnt == 0 || palCnt > UBXM_MAX_PALETTE)
				return Fail("Invalid UBXM submesh bone palette count");

			UBXMSubmesh& sm = out.submeshes[i];
			sm.materialIndex = matIdx;
			sm.indexOffset = idxOff;
			sm.indexCount = idxCnt;
			sm.palette.resize(palCnt);
			if (!ReadBytes(data, size, cursor, sm.palette.data(), palCnt * sizeof(std::uint16_t)))
				return Fail("Truncated UBXM submesh palette");
			for (std::uint16_t gb : sm.palette)
				if (gb >= hdr.boneCount)
					return Fail("UBXM palette bone index out of range");
		}

		out.vertices.resize(hdr.vertexCount);
		if (!ReadBytes(data, size, cursor, out.vertices.data(), std::size_t(hdr.vertexCount) * sizeof(UBXMVertex)))
			return Fail("Truncated UBXM vertex buffer");

		out.indices.resize(hdr.indexCount);
		if (!ReadBytes(data, size, cursor, out.indices.data(), std::size_t(hdr.indexCount) * sizeof(std::uint32_t)))
			return Fail("Truncated UBXM index buffer");

		for (std::uint32_t i = 0; i < hdr.submeshCount; ++i)
		{
			const auto& sm = out.submeshes[i];
			const std::uint8_t maxPal = static_cast<std::uint8_t>(sm.palette.size());
			for (std::uint32_t k = 0; k < sm.indexCount; ++k)
			{
				const std::uint32_t vi = out.indices[sm.indexOffset + k];
				if (vi >= hdr.vertexCount)
					return Fail("UBXM index out of range");
				const auto& v = out.vertices[vi];
				for (int j = 0; j < 4; ++j)
				{
					if (v.weights[j] > 0.f && v.indices[j] >= maxPal)
						return Fail("UBXM vertex bone palette index out of range");
				}
			}
		}

		return true;
	}

	// ---- Animation Policy ----

	inline bool ShouldUseKazotskyKick(
		bool bFeatureEnabled,
		bool bKazotskyEnabled,
		bool bIsAlive,
		bool bIsGhost)
	{
		return bFeatureEnabled && bKazotskyEnabled && bIsAlive && !bIsGhost;
	}

	inline float ComputeLoopingCycle(double flTime, float flDuration)
	{
		if (!std::isfinite(flTime) || !std::isfinite(flDuration) || flDuration <= 0.001f)
			return 0.f;
		double c = std::fmod(flTime / static_cast<double>(flDuration), 1.0);
		if (c < 0.0)
			c += 1.0;
		return static_cast<float>(c);
	}

	inline Vec3f VecLerp(const Vec3f& a, const Vec3f& b, float t)
	{
		return {
			a.x + (b.x - a.x) * t,
			a.y + (b.y - a.y) * t,
			a.z + (b.z - a.z) * t
		};
	}

	struct BoneHierarchyInfo
	{
		std::string name;
		int parent = -1;
	};

	// Build an anatomical upper-body blend mask for any TF2 class skeleton:
	//   0.00 = lower body (bip_pelvis, legs, pouches, dogtags) -> 100% Kazotsky Kick
	//   0.25 / 0.50 / 0.80 = bip_spine_0..2 -> smooth torso transition
	//   1.00 = bip_spine_3 + all descendants (neck, head, collars, arms, hands, fingers) -> 100% weapon pose
	// Order-independent (handles Engineer/Demo where child bone indices can precede siblings).
	inline std::vector<float> ComputeUpperBodyMask(const std::vector<BoneHierarchyInfo>& bones)
	{
		const std::size_t n = bones.size();
		std::vector<float> mask(n, 0.f);
		std::vector<std::uint8_t> explicitWeight(n, 0);

		for (std::size_t i = 0; i < n; ++i)
		{
			const std::string& name = bones[i].name;
			if (name == "bip_spine_0")
			{
				mask[i] = 0.25f;
				explicitWeight[i] = 1;
			}
			else if (name == "bip_spine_1")
			{
				mask[i] = 0.50f;
				explicitWeight[i] = 1;
			}
			else if (name == "bip_spine_2")
			{
				mask[i] = 0.80f;
				explicitWeight[i] = 1;
			}
			else if (name == "bip_spine_3")
			{
				mask[i] = 1.00f;
				explicitWeight[i] = 1;
			}
		}

		// Propagate explicit upper-body weights down to descendants (neck, head, arms, hands, fingers, etc.)
		for (std::size_t pass = 0; pass < n; ++pass)
		{
			bool changed = false;
			for (std::size_t i = 0; i < n; ++i)
			{
				if (explicitWeight[i])
					continue;
				const int p = bones[i].parent;
				if (p >= 0 && static_cast<std::size_t>(p) < n && explicitWeight[p] && mask[p] >= 1.f)
				{
					mask[i] = 1.00f;
					explicitWeight[i] = 1;
					changed = true;
				}
			}
			if (!changed)
				break;
		}
		return mask;
	}

	inline bool BlendBonePoses(
		const Vec3f* lowerPos,
		const Quatf* lowerQuat,
		const Vec3f* upperPos,
		const Quatf* upperQuat,
		const float* upperMask,
		std::size_t count,
		Vec3f* outPos,
		Quatf* outQuat)
	{
		if (!lowerPos || !lowerQuat || !upperPos || !upperQuat || !upperMask || !outPos || !outQuat)
			return false;

		for (std::size_t i = 0; i < count; ++i)
		{
			const float w = std::isfinite(upperMask[i]) ? std::clamp(upperMask[i], 0.f, 1.f) : 0.f;
			if (w <= 0.f)
			{
				outPos[i] = lowerPos[i];
				outQuat[i] = QuatNormalize(lowerQuat[i]);
			}
			else if (w >= 1.f)
			{
				outPos[i] = upperPos[i];
				outQuat[i] = QuatNormalize(upperQuat[i]);
			}
			else
			{
				outPos[i] = VecLerp(lowerPos[i], upperPos[i], w);
				outQuat[i] = QuatSlerp(lowerQuat[i], upperQuat[i], w);
			}
		}
		return true;
	}

	// ---- TF2 -> CC3 Skeleton Retargeter ----

	enum class SrcRole : int
	{
		Pelvis = 0,
		Spine0, Spine1, Spine2, Spine3,
		Neck, Head,
		CollarL, UpperArmL, LowerArmL, HandL,
		CollarR, UpperArmR, LowerArmR, HandR,
		HipL, KneeL, FootL, ToeL,
		HipR, KneeR, FootR, ToeR,
		// Fingers (all 9 TF2 classes have bip_{thumb,index,middle,ring,pinky}_{0,1,2}_{L,R})
		Thumb0L, Thumb1L, Thumb2L,
		Index0L, Index1L, Index2L,
		Middle0L, Middle1L, Middle2L,
		Ring0L, Ring1L, Ring2L,
		Pinky0L, Pinky1L, Pinky2L,
		Thumb0R, Thumb1R, Thumb2R,
		Index0R, Index1R, Index2R,
		Middle0R, Middle1R, Middle2R,
		Ring0R, Ring1R, Ring2R,
		Pinky0R, Pinky1R, Pinky2R,
		Count
	};

	struct RoleMapping
	{
		SrcRole role;
		const char* tf2Name;
		const char* ccName;
	};

	inline constexpr RoleMapping kRoleMappings[] = {
		{ SrcRole::Pelvis,    "bip_pelvis",     "CC_Base_Pelvis" },
		{ SrcRole::Spine0,    "bip_spine_0",    "CC_Base_Waist" },
		{ SrcRole::Spine1,    "bip_spine_1",    "CC_Base_Spine01" },
		{ SrcRole::Spine2,    "bip_spine_2",    "CC_Base_Spine02" },
		{ SrcRole::Spine3,    "bip_spine_3",    nullptr }, // blended into Spine02/Neck
		{ SrcRole::Neck,      "bip_neck",       "CC_Base_NeckTwist01" },
		{ SrcRole::Head,      "bip_head",       "CC_Base_Head" },

		{ SrcRole::CollarL,   "bip_collar_L",   "CC_Base_L_Clavicle" },
		{ SrcRole::UpperArmL, "bip_upperArm_L", "CC_Base_L_Upperarm" },
		{ SrcRole::LowerArmL, "bip_lowerArm_L", "CC_Base_L_Forearm" },
		{ SrcRole::HandL,     "bip_hand_L",     "CC_Base_L_Hand" },

		{ SrcRole::CollarR,   "bip_collar_R",   "CC_Base_R_Clavicle" },
		{ SrcRole::UpperArmR, "bip_upperArm_R", "CC_Base_R_Upperarm" },
		{ SrcRole::LowerArmR, "bip_lowerArm_R", "CC_Base_R_Forearm" },
		{ SrcRole::HandR,     "bip_hand_R",     "CC_Base_R_Hand" },

		{ SrcRole::HipL,      "bip_hip_L",      "CC_Base_L_Thigh" },
		{ SrcRole::KneeL,     "bip_knee_L",     "CC_Base_L_Calf" },
		{ SrcRole::FootL,     "bip_foot_L",     "CC_Base_L_Foot" },
		{ SrcRole::ToeL,      "bip_toe_L",      "CC_Base_L_ToeBase" },

		{ SrcRole::HipR,      "bip_hip_R",      "CC_Base_R_Thigh" },
		{ SrcRole::KneeR,     "bip_knee_R",     "CC_Base_R_Calf" },
		{ SrcRole::FootR,     "bip_foot_R",     "CC_Base_R_Foot" },
		{ SrcRole::ToeR,      "bip_toe_R",      "CC_Base_R_ToeBase" },

		{ SrcRole::Thumb0L,   "bip_thumb_0_L",  "CC_Base_L_Thumb1" },
		{ SrcRole::Thumb1L,   "bip_thumb_1_L",  "CC_Base_L_Thumb2" },
		{ SrcRole::Thumb2L,   "bip_thumb_2_L",  "CC_Base_L_Thumb3" },
		{ SrcRole::Index0L,   "bip_index_0_L",  "CC_Base_L_Index1" },
		{ SrcRole::Index1L,   "bip_index_1_L",  "CC_Base_L_Index2" },
		{ SrcRole::Index2L,   "bip_index_2_L",  "CC_Base_L_Index3" },
		{ SrcRole::Middle0L,  "bip_middle_0_L", "CC_Base_L_Mid1" },
		{ SrcRole::Middle1L,  "bip_middle_1_L", "CC_Base_L_Mid2" },
		{ SrcRole::Middle2L,  "bip_middle_2_L", "CC_Base_L_Mid3" },
		{ SrcRole::Ring0L,    "bip_ring_0_L",   "CC_Base_L_Ring1" },
		{ SrcRole::Ring1L,    "bip_ring_1_L",   "CC_Base_L_Ring2" },
		{ SrcRole::Ring2L,    "bip_ring_2_L",   "CC_Base_L_Ring3" },
		{ SrcRole::Pinky0L,   "bip_pinky_0_L",  "CC_Base_L_Pinky1" },
		{ SrcRole::Pinky1L,   "bip_pinky_1_L",  "CC_Base_L_Pinky2" },
		{ SrcRole::Pinky2L,   "bip_pinky_2_L",  "CC_Base_L_Pinky3" },

		{ SrcRole::Thumb0R,   "bip_thumb_0_R",  "CC_Base_R_Thumb1" },
		{ SrcRole::Thumb1R,   "bip_thumb_1_R",  "CC_Base_R_Thumb2" },
		{ SrcRole::Thumb2R,   "bip_thumb_2_R",  "CC_Base_R_Thumb3" },
		{ SrcRole::Index0R,   "bip_index_0_R",  "CC_Base_R_Index1" },
		{ SrcRole::Index1R,   "bip_index_1_R",  "CC_Base_R_Index2" },
		{ SrcRole::Index2R,   "bip_index_2_R",  "CC_Base_R_Index3" },
		{ SrcRole::Middle0R,  "bip_middle_0_R", "CC_Base_R_Mid1" },
		{ SrcRole::Middle1R,  "bip_middle_1_R", "CC_Base_R_Mid2" },
		{ SrcRole::Middle2R,  "bip_middle_2_R", "CC_Base_R_Mid3" },
		{ SrcRole::Ring0R,    "bip_ring_0_R",   "CC_Base_R_Ring1" },
		{ SrcRole::Ring1R,    "bip_ring_1_R",   "CC_Base_R_Ring2" },
		{ SrcRole::Ring2R,    "bip_ring_2_R",   "CC_Base_R_Ring3" },
		{ SrcRole::Pinky0R,   "bip_pinky_0_R",  "CC_Base_R_Pinky1" },
		{ SrcRole::Pinky1R,   "bip_pinky_1_R",  "CC_Base_R_Pinky2" },
		{ SrcRole::Pinky2R,   "bip_pinky_2_R",  "CC_Base_R_Pinky3" },
	};

	struct TF2BoneInfo
	{
		std::string name;
		Mat3x4 poseToBone; // Source MDL bone-to-bind inverse
	};

	struct RetargetProfile
	{
		int srcCount = 0;
		std::array<int, static_cast<int>(SrcRole::Count)> srcIdx = {};
		std::array<Quatf, static_cast<int>(SrcRole::Count)> srcBindRot = {}; // in Source Z-up world space
		std::array<Vec3f, static_cast<int>(SrcRole::Count)> srcBindPos = {}; // in Source Z-up world space
		std::array<int, static_cast<int>(SrcRole::Count)> dstIdx = {};
		float srcPelvisHeight = 42.f;
		float dstPelvisHeight = 41.f;
		float srcLegLength = 38.f;
		float dstLegLength = 38.f;
		float srcArmLength = 24.f;
		float dstArmLength = 24.f;
		float heightScale = 1.f;
		std::array<Quatf, static_cast<int>(SrcRole::Count)> align = {};
		float srcAnkleHeight = 5.f;
		float dstAnkleHeight = 4.f;
		float autoScale = 1.f;
		float torsoDepth = 6.f;
		float torsoWidth = 8.f;

		// Cached CC3 helper bone indices
		int dstRoot = -1;
		int dstHip = -1;
		int dstPelvis = -1;
		int dstNeck2 = -1;
		int dstLThighTwist1 = -1, dstLThighTwist2 = -1;
		int dstLCalfTwist1 = -1, dstLCalfTwist2 = -1;
		int dstLKneeShare = -1, dstLToeShare = -1;
		int dstRThighTwist1 = -1, dstRThighTwist2 = -1;
		int dstRCalfTwist1 = -1, dstRCalfTwist2 = -1;
		int dstRKneeShare = -1, dstRToeShare = -1;
		int dstLUpperTwist1 = -1, dstLUpperTwist2 = -1;
		int dstLForeTwist1 = -1, dstLForeTwist2 = -1;
		int dstLElbowShare = -1;
		int dstRUpperTwist1 = -1, dstRUpperTwist2 = -1;
		int dstRForeTwist1 = -1, dstRForeTwist2 = -1;
		int dstRElbowShare = -1;

		bool valid = false;
	};

	// Convert a Y-up Maya bind matrix (+X left, +Y up, +Z fwd) into Z-up Source world space (+X fwd, +Y left, +Z up).
	// Rotation matrix R = [ [0,0,1], [1,0,0], [0,1,0] ], det(R) = +1.
	inline Mat3x4 MayaYUpToSourceZUp()
	{
		Mat3x4 m;
		m.m[0][0] = 0.f; m.m[0][1] = 0.f; m.m[0][2] = 1.f; m.m[0][3] = 0.f;
		m.m[1][0] = 1.f; m.m[1][1] = 0.f; m.m[1][2] = 0.f; m.m[1][3] = 0.f;
		m.m[2][0] = 0.f; m.m[2][1] = 1.f; m.m[2][2] = 0.f; m.m[2][3] = 0.f;
		return m;
	}

	inline bool EqualCaseInsensitive(std::string_view a, std::string_view b)
	{
		if (a.size() != b.size())
			return false;
		for (std::size_t i = 0; i < a.size(); ++i)
		{
			const unsigned char ca = static_cast<unsigned char>(a[i]);
			const unsigned char cb = static_cast<unsigned char>(b[i]);
			const char la = (ca >= 'A' && ca <= 'Z') ? static_cast<char>(ca + 32) : static_cast<char>(ca);
			const char lb = (cb >= 'A' && cb <= 'Z') ? static_cast<char>(cb + 32) : static_cast<char>(cb);
			if (la != lb)
				return false;
		}
		return true;
	}

	inline void MeasureTorso(const UBXMModel& model, float& outDepth, float& outWidth)
	{
		const int waist = model.FindBone("CC_Base_Waist");
		const int spine1 = model.FindBone("CC_Base_Spine01");
		const int spine2 = model.FindBone("CC_Base_Spine02");
		if (waist < 0 || spine1 < 0 || spine2 < 0)
			return;

		const float axisX = model.bones[spine1].bindWorldPos.x;
		std::vector<float> depth, width;
		for (const auto& sm : model.submeshes)
		{
			for (std::uint32_t k = 0; k < sm.indexCount; ++k)
			{
				const UBXMVertex& v = model.vertices[model.indices[sm.indexOffset + k]];
				int best = 0;
				for (int j = 1; j < 4; ++j)
					if (v.weights[j] > v.weights[best])
						best = j;
				const int bone = sm.palette[v.indices[best]];
				if (bone != waist && bone != spine1 && bone != spine2)
					continue;
				if (v.pos[0] > axisX)
					depth.push_back(v.pos[0] - axisX);
				width.push_back(std::fabs(v.pos[1]));
			}
		}

		auto Percentile = [](std::vector<float>& values, float fraction, float fallback) {
			if (values.empty())
				return fallback;
			const std::size_t n = static_cast<std::size_t>(fraction * static_cast<float>(values.size() - 1));
			std::nth_element(values.begin(), values.begin() + n, values.end());
			return values[n];
		};
		outDepth = std::clamp(Percentile(depth, 0.85f, outDepth), 2.f, 14.f);
		outWidth = std::clamp(Percentile(width, 0.75f, outWidth), 3.f, 16.f);
	}

	inline RetargetProfile BuildRetargetProfile(const UBXMModel& dst, const std::vector<TF2BoneInfo>& srcBones)
	{
		RetargetProfile prof;
		prof.srcCount = static_cast<int>(srcBones.size());
		prof.srcIdx.fill(-1);
		prof.dstIdx.fill(-1);

		if (dst.bones.empty() || srcBones.empty())
			return prof;

		// Cache helper bones on CC3 destination
		prof.dstRoot = dst.FindBone("CC_Base_BoneRoot");
		prof.dstHip = dst.FindBone("CC_Base_Hip");
		prof.dstPelvis = dst.FindBone("CC_Base_Pelvis");
		prof.dstNeck2 = dst.FindBone("CC_Base_NeckTwist02");
		prof.dstLThighTwist1 = dst.FindBone("CC_Base_L_ThighTwist01");
		prof.dstLThighTwist2 = dst.FindBone("CC_Base_L_ThighTwist02");
		prof.dstLCalfTwist1 = dst.FindBone("CC_Base_L_CalfTwist01");
		prof.dstLCalfTwist2 = dst.FindBone("CC_Base_L_CalfTwist02");
		prof.dstLKneeShare = dst.FindBone("CC_Base_L_KneeShareBone");
		prof.dstLToeShare = dst.FindBone("CC_Base_L_ToeBaseShareBone");
		prof.dstRThighTwist1 = dst.FindBone("CC_Base_R_ThighTwist01");
		prof.dstRThighTwist2 = dst.FindBone("CC_Base_R_ThighTwist02");
		prof.dstRCalfTwist1 = dst.FindBone("CC_Base_R_CalfTwist01");
		prof.dstRCalfTwist2 = dst.FindBone("CC_Base_R_CalfTwist02");
		prof.dstRKneeShare = dst.FindBone("CC_Base_R_KneeShareBone");
		prof.dstRToeShare = dst.FindBone("CC_Base_R_ToeBaseShareBone");
		prof.dstLUpperTwist1 = dst.FindBone("CC_Base_L_UpperarmTwist01");
		prof.dstLUpperTwist2 = dst.FindBone("CC_Base_L_UpperarmTwist02");
		prof.dstLForeTwist1 = dst.FindBone("CC_Base_L_ForearmTwist01");
		prof.dstLForeTwist2 = dst.FindBone("CC_Base_L_ForearmTwist02");
		prof.dstLElbowShare = dst.FindBone("CC_Base_L_ElbowShareBone");
		prof.dstRUpperTwist1 = dst.FindBone("CC_Base_R_UpperarmTwist01");
		prof.dstRUpperTwist2 = dst.FindBone("CC_Base_R_UpperarmTwist02");
		prof.dstRForeTwist1 = dst.FindBone("CC_Base_R_ForearmTwist01");
		prof.dstRForeTwist2 = dst.FindBone("CC_Base_R_ForearmTwist02");
		prof.dstRElbowShare = dst.FindBone("CC_Base_R_ElbowShareBone");

		std::vector<Mat3x4> rawBindWorld(srcBones.size());
		for (std::size_t i = 0; i < srcBones.size(); ++i)
			rawBindWorld[i] = MatInvertRigid(srcBones[i].poseToBone);

		for (const auto& rm : kRoleMappings)
		{
			const int ri = static_cast<int>(rm.role);
			if (rm.ccName)
				prof.dstIdx[ri] = dst.FindBone(rm.ccName);
			for (std::size_t i = 0; i < srcBones.size(); ++i)
			{
				if (EqualCaseInsensitive(srcBones[i].name, rm.tf2Name))
				{
					prof.srcIdx[ri] = static_cast<int>(i);
					break;
				}
			}
		}

		// Require core biped bones
		const int sPelvis = prof.srcIdx[static_cast<int>(SrcRole::Pelvis)];
		const int sHead = prof.srcIdx[static_cast<int>(SrcRole::Head)];
		if (sPelvis < 0 || sHead < 0 || prof.dstPelvis < 0)
			return prof;

		// Auto-detect whether this class MDL stores bind poses in Maya Y-up or Source Z-up
		const Vec3f rawHeadDelta = rawBindWorld[sHead].Origin() - rawBindWorld[sPelvis].Origin();
		const bool isYUp = std::fabs(rawHeadDelta.y) > std::fabs(rawHeadDelta.z);
		const Mat3x4 bindFix = isYUp ? MayaYUpToSourceZUp() : MatIdentity();

		for (int ri = 0; ri < static_cast<int>(SrcRole::Count); ++ri)
		{
			const int si = prof.srcIdx[ri];
			if (si >= 0)
			{
				const Mat3x4 fixed = MatMul(bindFix, rawBindWorld[si]);
				prof.srcBindPos[ri] = fixed.Origin();
				prof.srcBindRot[ri] = MatToQuat(fixed);
			}
		}

		// Compute anatomical proportions for accurate IK + foot-grounding
		prof.srcPelvisHeight = std::max(10.f, prof.srcBindPos[static_cast<int>(SrcRole::Pelvis)].z);
		prof.dstPelvisHeight = std::max(10.f, dst.bones[prof.dstPelvis].bindWorldPos.z);

		auto ChainLenSrc = [&](SrcRole a, SrcRole b, SrcRole c) -> float {
			const int ia = prof.srcIdx[static_cast<int>(a)];
			const int ib = prof.srcIdx[static_cast<int>(b)];
			const int ic = prof.srcIdx[static_cast<int>(c)];
			if (ia < 0 || ib < 0 || ic < 0)
				return 0.f;
			return Length(prof.srcBindPos[static_cast<int>(b)] - prof.srcBindPos[static_cast<int>(a)])
				+ Length(prof.srcBindPos[static_cast<int>(c)] - prof.srcBindPos[static_cast<int>(b)]);
		};
		auto ChainLenDst = [&](SrcRole a, SrcRole b, SrcRole c) -> float {
			const int ia = prof.dstIdx[static_cast<int>(a)];
			const int ib = prof.dstIdx[static_cast<int>(b)];
			const int ic = prof.dstIdx[static_cast<int>(c)];
			if (ia < 0 || ib < 0 || ic < 0)
				return 0.f;
			return Length(dst.bones[ib].bindWorldPos - dst.bones[ia].bindWorldPos)
				+ Length(dst.bones[ic].bindWorldPos - dst.bones[ib].bindWorldPos);
		};

		const float sLegL = ChainLenSrc(SrcRole::HipL, SrcRole::KneeL, SrcRole::FootL);
		const float sLegR = ChainLenSrc(SrcRole::HipR, SrcRole::KneeR, SrcRole::FootR);
		const float dLegL = ChainLenDst(SrcRole::HipL, SrcRole::KneeL, SrcRole::FootL);
		const float dLegR = ChainLenDst(SrcRole::HipR, SrcRole::KneeR, SrcRole::FootR);
		prof.srcLegLength = std::max(10.f, (sLegL + sLegR) * 0.5f);
		prof.dstLegLength = std::max(10.f, (dLegL + dLegR) * 0.5f);

		const float sArmL = ChainLenSrc(SrcRole::UpperArmL, SrcRole::LowerArmL, SrcRole::HandL);
		const float sArmR = ChainLenSrc(SrcRole::UpperArmR, SrcRole::LowerArmR, SrcRole::HandR);
		const float dArmL = ChainLenDst(SrcRole::UpperArmL, SrcRole::LowerArmL, SrcRole::HandL);
		const float dArmR = ChainLenDst(SrcRole::UpperArmR, SrcRole::LowerArmR, SrcRole::HandR);
		prof.srcArmLength = std::max(8.f, (sArmL + sArmR) * 0.5f);
		prof.dstArmLength = std::max(8.f, (dArmL + dArmR) * 0.5f);

		prof.heightScale = std::clamp(prof.dstPelvisHeight / prof.srcPelvisHeight, 0.5f, 2.0f);
		struct AlignPair { SrcRole bone; SrcRole child; };
		static constexpr AlignPair kAlignPairs[] = {
			{ SrcRole::UpperArmL, SrcRole::LowerArmL }, { SrcRole::LowerArmL, SrcRole::HandL }, { SrcRole::HandL, SrcRole::Middle0L },
			{ SrcRole::UpperArmR, SrcRole::LowerArmR }, { SrcRole::LowerArmR, SrcRole::HandR }, { SrcRole::HandR, SrcRole::Middle0R },
			{ SrcRole::HipL, SrcRole::KneeL }, { SrcRole::KneeL, SrcRole::FootL },
			{ SrcRole::HipR, SrcRole::KneeR }, { SrcRole::KneeR, SrcRole::FootR },
			{ SrcRole::Thumb0L, SrcRole::Thumb1L }, { SrcRole::Thumb1L, SrcRole::Thumb2L },
			{ SrcRole::Index0L, SrcRole::Index1L }, { SrcRole::Index1L, SrcRole::Index2L },
			{ SrcRole::Middle0L, SrcRole::Middle1L }, { SrcRole::Middle1L, SrcRole::Middle2L },
			{ SrcRole::Ring0L, SrcRole::Ring1L }, { SrcRole::Ring1L, SrcRole::Ring2L },
			{ SrcRole::Pinky0L, SrcRole::Pinky1L }, { SrcRole::Pinky1L, SrcRole::Pinky2L },
			{ SrcRole::Thumb0R, SrcRole::Thumb1R }, { SrcRole::Thumb1R, SrcRole::Thumb2R },
			{ SrcRole::Index0R, SrcRole::Index1R }, { SrcRole::Index1R, SrcRole::Index2R },
			{ SrcRole::Middle0R, SrcRole::Middle1R }, { SrcRole::Middle1R, SrcRole::Middle2R },
			{ SrcRole::Ring0R, SrcRole::Ring1R }, { SrcRole::Ring1R, SrcRole::Ring2R },
			{ SrcRole::Pinky0R, SrcRole::Pinky1R }, { SrcRole::Pinky1R, SrcRole::Pinky2R },
		};
		for (const auto& pair : kAlignPairs)
		{
			const int a = static_cast<int>(pair.bone), b = static_cast<int>(pair.child);
			if (prof.srcIdx[a] < 0 || prof.srcIdx[b] < 0 || prof.dstIdx[a] < 0 || prof.dstIdx[b] < 0)
				continue;
			prof.align[a] = QuatFromTwoVectors(
				dst.bones[prof.dstIdx[b]].bindWorldPos - dst.bones[prof.dstIdx[a]].bindWorldPos,
				prof.srcBindPos[b] - prof.srcBindPos[a]);
		}
		for (int f = 0; f < 10; ++f)
		{
			const int middle = static_cast<int>(SrcRole::Thumb0L) + f * 3 + 1;
			prof.align[middle + 1] = prof.align[middle];
		}

		auto SrcHeight = [&](SrcRole l, SrcRole r, float fallback) {
			const int a = static_cast<int>(l), b = static_cast<int>(r);
			if (prof.srcIdx[a] < 0 || prof.srcIdx[b] < 0)
				return fallback;
			return (prof.srcBindPos[a].z + prof.srcBindPos[b].z) * 0.5f;
		};
		prof.srcAnkleHeight = SrcHeight(SrcRole::FootL, SrcRole::FootR, prof.srcAnkleHeight);
		const int dFootL = prof.dstIdx[static_cast<int>(SrcRole::FootL)];
		if (dFootL >= 0)
			prof.dstAnkleHeight = dst.bones[dFootL].bindWorldPos.z;

		const int dHead = prof.dstIdx[static_cast<int>(SrcRole::Head)];
		if (dHead >= 0 && dst.bones[dHead].bindWorldPos.z > 1.f)
			prof.autoScale = std::clamp(prof.srcBindPos[static_cast<int>(SrcRole::Head)].z / dst.bones[dHead].bindWorldPos.z, 0.85f, 1.25f);

		MeasureTorso(dst, prof.torsoDepth, prof.torsoWidth);

		prof.valid = true;
		return prof;
	}

	struct RetargetParams
	{
		Vec3f entityOrigin = {};
		float entityScale = 1.f;
		float extraScale = 1.f;
		bool enableLegIK = true;
		bool enableArmClearance = true;
		bool autoScale = true;
	};

	// Retarget a live TF2 bone array (`srcBones`, size >= prof.srcCount) into skinning matrices
	// `outSkinning` (size == dst.bones.size()), ready to upload directly to VS_Skinned c8+.
	inline bool RetargetPose(
		const UBXMModel& dst,
		const RetargetProfile& prof,
		const Mat3x4* srcBones,
		int srcBoneCount,
		const RetargetParams& params,
		std::vector<Mat3x4>& outSkinning,
		std::vector<Mat3x4>* outWorld = nullptr)
	{
		if (!prof.valid || !srcBones || srcBoneCount < prof.srcCount)
			return false;

		const std::size_t nDst = dst.bones.size();
		std::vector<Mat3x4> world(nDst);
		std::vector<Quatf> worldRot(nDst);
		std::vector<Vec3f> worldPos(nDst);
		std::vector<bool> solved(nDst, false);

		// Compute effective destination scale
		const float userScale = std::clamp(params.extraScale, 0.25f, 3.0f) * std::clamp(params.entityScale, 0.1f, 5.0f)
			* (params.autoScale ? prof.autoScale : 1.f);
		const float legRatio = prof.dstLegLength * userScale / prof.srcLegLength;

		// Precompute source world rotation deltas: delta_i = R_src_live * inv(R_src_bind)
		auto HasSrc = [&](SrcRole r) -> bool {
			const int si = prof.srcIdx[static_cast<int>(r)];
			return si >= 0 && si < srcBoneCount && IsFinite(srcBones[si]);
		};
		auto SrcDelta = [&](SrcRole r) -> Quatf {
			const int ri = static_cast<int>(r);
			const int si = prof.srcIdx[ri];
			const Quatf live = MatToQuat(srcBones[si]);
			return QuatNormalize(QuatMul(live, QuatConj(prof.srcBindRot[ri])));
		};
		auto SrcPos = [&](SrcRole r) -> Vec3f {
			return srcBones[prof.srcIdx[static_cast<int>(r)]].Origin();
		};

		// Build fast destination-index -> SrcRole lookup for strict topological passes
		std::vector<int> dstToRole(nDst, -1);
		for (int ri = 0; ri < static_cast<int>(SrcRole::Count); ++ri)
		{
			const int di = prof.dstIdx[ri];
			if (di >= 0 && static_cast<std::size_t>(di) < nDst)
				dstToRole[di] = ri;
		}

		// Set root + pelvis world transform anchored to entityOrigin so feet never float/sink
		const int sPelvis = prof.srcIdx[static_cast<int>(SrcRole::Pelvis)];
		const Vec3f livePelvisPos = srcBones[sPelvis].Origin();
		const Quatf pelvisDelta = SrcDelta(SrcRole::Pelvis);
		const Vec3f relPelvis = livePelvisPos - params.entityOrigin;
		const float srcScale = std::max(0.1f, params.entityScale);
		const Vec3f mappedPelvisPos = params.entityOrigin + Vec3f{
			relPelvis.x * legRatio / srcScale,
			relPelvis.y * legRatio / srcScale,
			std::max(prof.dstAnkleHeight * userScale,
				prof.dstPelvisHeight * userScale + (relPelvis.z / srcScale - prof.srcPelvisHeight) * legRatio)
		};

		// Pass 1: Strict topological FK (dst.bones is guaranteed parent-before-child).
		// Every bone's parent is finalized before its children, including unmapped intermediates like NeckTwist02.
		for (std::size_t i = 0; i < nDst; ++i)
		{
			const int p = dst.bones[i].parent;
			if (static_cast<int>(i) == prof.dstHip || static_cast<int>(i) == prof.dstPelvis)
			{
				worldPos[i] = mappedPelvisPos;
				worldRot[i] = QuatNormalize(QuatMul(pelvisDelta, dst.bones[i].bindWorldRot));
				solved[i] = true;
				continue;
			}

			if (p < 0)
			{
				worldPos[i] = params.entityOrigin + QuatRotate(pelvisDelta, dst.bones[i].bindWorldPos * userScale);
				worldRot[i] = QuatNormalize(QuatMul(pelvisDelta, dst.bones[i].bindWorldRot));
			}
			else
			{
				worldPos[i] = worldPos[p] + QuatRotate(worldRot[p], dst.bones[i].bindLocal.Origin() * userScale);
				const int ri = dstToRole[i];
				if (ri >= 0 && HasSrc(static_cast<SrcRole>(ri)))
				{
					const Quatf delta = QuatMul(SrcDelta(static_cast<SrcRole>(ri)), prof.align[ri]);
					worldRot[i] = QuatNormalize(QuatMul(delta, dst.bones[i].bindWorldRot));
					solved[i] = true;
				}
				else
				{
					worldRot[i] = QuatNormalize(QuatMul(worldRot[p], MatToQuat(dst.bones[i].bindLocal)));
				}
			}
		}

		// Smooth NeckTwist02 between NeckTwist01 and Head
		if (prof.dstNeck2 >= 0 && HasSrc(SrcRole::Neck) && HasSrc(SrcRole::Head))
		{
			const int dNeck = prof.dstIdx[static_cast<int>(SrcRole::Neck)];
			const int dHead = prof.dstIdx[static_cast<int>(SrcRole::Head)];
			if (dNeck >= 0 && dHead >= 0)
			{
				const Quatf neckDelta = SrcDelta(SrcRole::Neck);
				const Quatf headDelta = SrcDelta(SrcRole::Head);
				const Quatf midDelta = QuatSlerp(neckDelta, headDelta, 0.5f);
				worldRot[prof.dstNeck2] = QuatNormalize(QuatMul(midDelta, dst.bones[prof.dstNeck2].bindWorldRot));
			}
		}

		auto SolveLimb = [&](int dU, int dL, int dE, const Vec3f& targetEnd, const Vec3f& poleHint) {
			const auto ik = SolveTwoBoneIK(
				worldPos[dU], worldPos[dL], worldPos[dE],
				worldRot[dU], worldRot[dL],
				targetEnd, poleHint);
			if (IsFinite(ik.midPos) && IsFinite(ik.endPos))
			{
				worldRot[dU] = ik.upperRot;
				worldRot[dL] = ik.lowerRot;
				worldPos[dL] = ik.midPos;
				worldPos[dE] = ik.endPos;
			}
		};

		auto ApplyLegIK = [&](SrcRole rUpper, SrcRole rLower, SrcRole rEnd) {
			if (!HasSrc(rUpper) || !HasSrc(rLower) || !HasSrc(rEnd))
				return;
			const int dU = prof.dstIdx[static_cast<int>(rUpper)];
			const int dL = prof.dstIdx[static_cast<int>(rLower)];
			const int dE = prof.dstIdx[static_cast<int>(rEnd)];
			if (dU < 0 || dL < 0 || dE < 0)
				return;

			const Vec3f relFoot = SrcPos(rEnd) - params.entityOrigin;
			const Vec3f targetEnd = params.entityOrigin + Vec3f{
				relFoot.x * legRatio / srcScale,
				relFoot.y * legRatio / srcScale,
				std::max(prof.dstAnkleHeight * userScale * 0.6f,
					prof.dstAnkleHeight * userScale + (relFoot.z / srcScale - prof.srcAnkleHeight) * legRatio)
			};
			SolveLimb(dU, dL, dE, targetEnd, worldPos[dU] + (SrcPos(rLower) - SrcPos(rUpper)) * (legRatio / srcScale));
		};

		if (params.enableLegIK)
		{
			ApplyLegIK(SrcRole::HipL, SrcRole::KneeL, SrcRole::FootL);
			ApplyLegIK(SrcRole::HipR, SrcRole::KneeR, SrcRole::FootR);
		}

		const int dNeckBone = prof.dstIdx[static_cast<int>(SrcRole::Neck)];
		if (params.enableArmClearance && prof.dstPelvis >= 0 && dNeckBone >= 0 && HasSrc(SrcRole::Spine2))
		{
			const Vec3f bottom = worldPos[prof.dstPelvis];
			const Vec3f axis = worldPos[dNeckBone] - bottom;
			const float axisLenSq = std::max(1e-3f, LengthSq(axis));
			const Quatf chest = SrcDelta(SrcRole::Spine2);
			const float depth = (prof.torsoDepth + 1.f) * userScale;
			const float width = (prof.torsoWidth + 1.f) * userScale;

			auto Push = [&](const Vec3f& point) -> Vec3f {
				const float t = Dot(point - bottom, axis) / axisLenSq;
				if (t <= 0.f || t >= 1.f)
					return {};
				const Vec3f local = QuatRotate(QuatConj(chest), point - (bottom + axis * t));
				const float q = (local.x * local.x) / (depth * depth) + (local.y * local.y) / (width * width);
				if (q >= 1.f)
					return {};
				Vec3f out = local;
				if (local.x > -0.3f * depth)
					out.x = depth * std::sqrt(std::max(0.f, 1.f - (local.y * local.y) / (width * width)));
				else
					out = local * (1.f / std::sqrt(std::max(0.05f, q)));
				out.z = local.z;
				return QuatRotate(chest, out - local);
			};

			auto ClearArm = [&](SrcRole rUpper, SrcRole rLower, SrcRole rEnd) {
				const int dU = prof.dstIdx[static_cast<int>(rUpper)];
				const int dL = prof.dstIdx[static_cast<int>(rLower)];
				const int dE = prof.dstIdx[static_cast<int>(rEnd)];
				if (dU < 0 || dL < 0 || dE < 0)
					return;
				const Vec3f wristPush = Push(worldPos[dE]);
				const Vec3f midPush = Push((worldPos[dL] + worldPos[dE]) * 0.5f) * 1.6f;
				const Vec3f push = LengthSq(wristPush) > LengthSq(midPush) ? wristPush : midPush;
				if (LengthSq(push) < 1e-4f)
					return;
				SolveLimb(dU, dL, dE, worldPos[dE] + push, worldPos[dL] + push * 0.5f);
			};
			ClearArm(SrcRole::UpperArmL, SrcRole::LowerArmL, SrcRole::HandL);
			ClearArm(SrcRole::UpperArmR, SrcRole::LowerArmR, SrcRole::HandR);
		}

		// Pass 3: Strict topological post-IK propagation.
		// Updates BOTH worldPos AND worldRot of every unmapped descendant (Twist01/02, ShareBones,
		// FacialBone, Eyes, Jaw, Teeth, Tongue, Toes, Ribs) and updates worldPos of mapped descendants
		// (Head, Fingers, ToeBase) so zero bones remain stale after IK or NeckTwist02 smoothing!
		auto IsIKOrRoot = [&](int idx) -> bool {
			return idx == prof.dstRoot || idx == prof.dstHip || idx == prof.dstPelvis || idx == prof.dstNeck2
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::HipL)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::KneeL)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::FootL)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::HipR)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::KneeR)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::FootR)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::UpperArmL)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::LowerArmL)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::HandL)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::UpperArmR)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::LowerArmR)]
				|| idx == prof.dstIdx[static_cast<int>(SrcRole::HandR)];
		};

		for (std::size_t i = 0; i < nDst; ++i)
		{
			const int idx = static_cast<int>(i);
			const int p = dst.bones[i].parent;
			if (p < 0 || IsIKOrRoot(idx))
				continue;

			worldPos[i] = worldPos[p] + QuatRotate(worldRot[p], dst.bones[i].bindLocal.Origin() * userScale);
			if (!solved[i])
				worldRot[i] = QuatNormalize(QuatMul(worldRot[p], MatToQuat(dst.bones[i].bindLocal)));
		}

		// Gentle forearm pronation/supination twist distribution (maintaining strict Twist01 -> Twist02 hierarchy)
		auto ApplyForearmTwist = [&](int dForearm, int dHand, int dTwist1, int dTwist2) {
			if (dForearm < 0 || dHand < 0 || dTwist1 < 0)
				return;
			const Vec3f limbAxis = dst.bones[dHand].bindLocal.Origin();
			const Quatf relRot = QuatNormalize(QuatMul(QuatConj(worldRot[dForearm]), worldRot[dHand]));
			const Quatf bindLocalRot = MatToQuat(dst.bones[dHand].bindLocal);
			const Quatf deltaLocal = QuatNormalize(QuatMul(relRot, QuatConj(bindLocalRot)));
			Quatf swing, twist;
			SwingTwistDecompose(deltaLocal, limbAxis, swing, twist);

			const Quatf halfTwist = QuatSlerp({ 0.f, 0.f, 0.f, 1.f }, twist, 0.5f);
			worldPos[dTwist1] = worldPos[dForearm] + QuatRotate(worldRot[dForearm], dst.bones[dTwist1].bindLocal.Origin() * userScale);
			worldRot[dTwist1] = QuatNormalize(QuatMul(worldRot[dForearm], QuatMul(MatToQuat(dst.bones[dTwist1].bindLocal), halfTwist)));
			if (dTwist2 >= 0)
			{
				const int p2 = dst.bones[dTwist2].parent;
				if (p2 >= 0)
				{
					worldPos[dTwist2] = worldPos[p2] + QuatRotate(worldRot[p2], dst.bones[dTwist2].bindLocal.Origin() * userScale);
					worldRot[dTwist2] = QuatNormalize(QuatMul(worldRot[p2], QuatMul(MatToQuat(dst.bones[dTwist2].bindLocal), halfTwist)));
				}
			}
		};

		auto ApplyShareBone = [&](int dShare, int dA, int dB) {
			if (dShare < 0 || dA < 0 || dB < 0)
				return;
			const int p = dst.bones[dShare].parent;
			if (p >= 0)
				worldPos[dShare] = worldPos[p] + QuatRotate(worldRot[p], dst.bones[dShare].bindLocal.Origin() * userScale);
			worldRot[dShare] = QuatSlerp(worldRot[dA], worldRot[dB], 0.5f);
		};

		ApplyForearmTwist(prof.dstIdx[static_cast<int>(SrcRole::LowerArmL)], prof.dstIdx[static_cast<int>(SrcRole::HandL)], prof.dstLForeTwist1, prof.dstLForeTwist2);
		ApplyForearmTwist(prof.dstIdx[static_cast<int>(SrcRole::LowerArmR)], prof.dstIdx[static_cast<int>(SrcRole::HandR)], prof.dstRForeTwist1, prof.dstRForeTwist2);

		ApplyShareBone(prof.dstLKneeShare, prof.dstIdx[static_cast<int>(SrcRole::HipL)], prof.dstIdx[static_cast<int>(SrcRole::KneeL)]);
		ApplyShareBone(prof.dstRKneeShare, prof.dstIdx[static_cast<int>(SrcRole::HipR)], prof.dstIdx[static_cast<int>(SrcRole::KneeR)]);
		ApplyShareBone(prof.dstLElbowShare, prof.dstIdx[static_cast<int>(SrcRole::UpperArmL)], prof.dstIdx[static_cast<int>(SrcRole::LowerArmL)]);
		ApplyShareBone(prof.dstRElbowShare, prof.dstIdx[static_cast<int>(SrcRole::UpperArmR)], prof.dstIdx[static_cast<int>(SrcRole::LowerArmR)]);
		ApplyShareBone(prof.dstLToeShare, prof.dstIdx[static_cast<int>(SrcRole::FootL)], prof.dstIdx[static_cast<int>(SrcRole::ToeL)]);
		ApplyShareBone(prof.dstRToeShare, prof.dstIdx[static_cast<int>(SrcRole::FootR)], prof.dstIdx[static_cast<int>(SrcRole::ToeR)]);

		// Build final world & skinning matrices: skin_i = world_i * scale * invBind_i
		outSkinning.resize(nDst);
		for (std::size_t i = 0; i < nDst; ++i)
		{
			Mat3x4 w = QuatPosToMat(worldRot[i], worldPos[i]);
			if (std::fabs(userScale - 1.f) > 1e-4f)
			{
				for (int r = 0; r < 3; ++r)
					for (int c = 0; c < 3; ++c)
						w.m[r][c] *= userScale;
			}
			world[i] = w;
			outSkinning[i] = MatMul(w, dst.bones[i].invBind);
		}
		if (outWorld)
			*outWorld = std::move(world);
		return true;
	}

	inline constexpr int VIEW_ARM_JOINTS = 18;

	inline constexpr float ARM_MESH_START = 0.45f;

	struct ArmMesh
	{
		std::vector<UBXMVertex> vertices;
		std::vector<std::uint32_t> indices;
		std::vector<UBXMSubmesh> submeshes;
	};

	inline ArmMesh BuildArmMesh(const UBXMModel& model)
	{
		std::vector<std::uint8_t> armBone(model.bones.size(), 0), keptBone(model.bones.size(), 0);
		for (std::size_t i = 0; i < model.bones.size(); ++i)
		{
			const UBXMBone& b = model.bones[i];
			const bool upper = b.name == "CC_Base_L_Upperarm" || b.name == "CC_Base_R_Upperarm";
			armBone[i] = upper || (b.parent >= 0 && armBone[b.parent]);
			keptBone[i] = armBone[i] || b.name == "CC_Base_L_Clavicle" || b.name == "CC_Base_R_Clavicle";
		}

		std::array<Vec3f, 2> upperArm = {}, forearm = {};
		for (int side = 0; side < 2; ++side)
		{
			const int u = model.FindBone(side == 0 ? "CC_Base_L_Upperarm" : "CC_Base_R_Upperarm");
			const int f = model.FindBone(side == 0 ? "CC_Base_L_Forearm" : "CC_Base_R_Forearm");
			if (u < 0 || f < 0)
				return {};
			upperArm[side] = model.bones[u].bindWorldPos;
			forearm[side] = model.bones[f].bindWorldPos;
		}

		auto AlongArm = [&](const UBXMVertex& v) {
			const int side = v.pos[1] >= 0.f ? 0 : 1;
			const Vec3f axis = forearm[side] - upperArm[side];
			return Dot(Vec3f{ v.pos[0], v.pos[1], v.pos[2] } - upperArm[side], axis) / std::max(1e-3f, LengthSq(axis));
		};

		ArmMesh out;
		for (const auto& sm : model.submeshes)
		{
			std::unordered_map<std::uint32_t, std::uint32_t> remap;
			UBXMSubmesh arm = sm;
			arm.indexOffset = static_cast<std::uint32_t>(out.indices.size());

			auto ArmWeight = [&](const UBXMVertex& v) {
				float w = 0.f;
				for (int j = 0; j < 4; ++j)
					if (v.weights[j] > 0.f && armBone[sm.palette[v.indices[j]]])
						w += v.weights[j];
				return w;
			};

			for (std::uint32_t k = 0; k + 2 < sm.indexCount; k += 3)
			{
				const std::uint32_t* tri = &model.indices[sm.indexOffset + k];
				if (ArmWeight(model.vertices[tri[0]]) < 0.5f || ArmWeight(model.vertices[tri[1]]) < 0.5f || ArmWeight(model.vertices[tri[2]]) < 0.5f)
					continue;
				if (AlongArm(model.vertices[tri[0]]) < ARM_MESH_START || AlongArm(model.vertices[tri[1]]) < ARM_MESH_START || AlongArm(model.vertices[tri[2]]) < ARM_MESH_START)
					continue;
				for (int c = 0; c < 3; ++c)
				{
					const auto [it, added] = remap.emplace(tri[c], static_cast<std::uint32_t>(out.vertices.size()));
					if (added)
					{
						UBXMVertex v = model.vertices[tri[c]];
						float total = 0.f;
						for (int j = 0; j < 4; ++j)
						{
							if (v.weights[j] > 0.f && !keptBone[sm.palette[v.indices[j]]])
							{
								v.weights[j] = 0.f;
								v.indices[j] = 0;
							}
							total += v.weights[j];
						}
						for (int j = 0; j < 4; ++j)
							v.weights[j] /= total;
						out.vertices.push_back(v);
					}
					out.indices.push_back(it->second);
				}
			}

			arm.indexCount = static_cast<std::uint32_t>(out.indices.size()) - arm.indexOffset;
			if (arm.indexCount)
				out.submeshes.push_back(std::move(arm));
		}
		return out;
	}

	struct ViewArmSide
	{
		bool valid = false;
		std::array<int, VIEW_ARM_JOINTS> src = {};
		std::array<int, VIEW_ARM_JOINTS> dst = {};
		std::array<Vec3f, 5> tipAxis = {};
		float scale = 1.f;
		int clavicle = -1, elbowShare = -1;
		std::array<int, 2> upperTwist = { -1, -1 };
		std::array<int, 2> foreTwist = { -1, -1 };
	};

	struct ViewArmProfile
	{
		std::array<ViewArmSide, 2> side = {};
		int srcCount = 0;
		bool valid = false;
	};

	inline ViewArmProfile BuildViewArmProfile(const UBXMModel& dst, const std::vector<TF2BoneInfo>& srcBones)
	{
		ViewArmProfile prof;
		prof.srcCount = static_cast<int>(srcBones.size());

		auto FindSrc = [&](const std::string& name) {
			for (std::size_t i = 0; i < srcBones.size(); ++i)
				if (EqualCaseInsensitive(srcBones[i].name, name))
					return static_cast<int>(i);
			return -1;
		};

		static constexpr const char* kSrcFingers[5] = { "thumb", "index", "middle", "ring", "pinky" };
		static constexpr const char* kDstFingers[5] = { "Thumb", "Index", "Mid", "Ring", "Pinky" };

		for (int s = 0; s < 2; ++s)
		{
			ViewArmSide& side = prof.side[s];
			const std::string tf = s == 0 ? "_L" : "_R";
			const std::string cc = s == 0 ? "CC_Base_L_" : "CC_Base_R_";

			side.src[0] = FindSrc("bip_upperArm" + tf);
			side.src[1] = FindSrc("bip_lowerArm" + tf);
			side.src[2] = FindSrc("bip_hand" + tf);
			side.dst[0] = dst.FindBone((cc + "Upperarm").c_str());
			side.dst[1] = dst.FindBone((cc + "Forearm").c_str());
			side.dst[2] = dst.FindBone((cc + "Hand").c_str());
			for (int f = 0; f < 5; ++f)
			{
				for (int j = 0; j < 3; ++j)
				{
					side.src[3 + f * 3 + j] = FindSrc(std::string("bip_") + kSrcFingers[f] + "_" + std::to_string(j) + tf);
					side.dst[3 + f * 3 + j] = dst.FindBone((cc + kDstFingers[f] + std::to_string(j + 1)).c_str());
				}
			}

			bool complete = true;
			for (int i = 0; i < VIEW_ARM_JOINTS; ++i)
				complete &= side.src[i] >= 0 && side.dst[i] >= 0;
			if (!complete)
				continue;

			auto SrcBind = [&](int joint) { return MatInvertRigid(srcBones[side.src[joint]].poseToBone); };
			for (int f = 0; f < 5; ++f)
			{
				const Mat3x4 tip = SrcBind(3 + f * 3 + 2);
				const Vec3f segment = tip.Origin() - SrcBind(3 + f * 3 + 1).Origin();
				side.tipAxis[f] = Normalize(MatTransformDir(MatInvertRigid(tip), segment));
			}

			const int middle = 3 + 2 * 3;
			auto HandSizeSrc = Length(SrcBind(middle).Origin() - SrcBind(2).Origin())
				+ Length(SrcBind(middle + 1).Origin() - SrcBind(middle).Origin())
				+ Length(SrcBind(middle + 2).Origin() - SrcBind(middle + 1).Origin());
			auto Bind = [&](int joint) { return dst.bones[side.dst[joint]].bindWorldPos; };
			const float handSizeDst = Length(Bind(middle) - Bind(2)) + Length(Bind(middle + 1) - Bind(middle)) + Length(Bind(middle + 2) - Bind(middle + 1));
			if (handSizeDst < 0.1f)
				continue;
			side.scale = std::clamp(HandSizeSrc / handSizeDst, 0.7f, 2.5f);

			side.clavicle = dst.FindBone((cc + "Clavicle").c_str());
			side.elbowShare = dst.FindBone((cc + "ElbowShareBone").c_str());
			side.upperTwist = { dst.FindBone((cc + "UpperarmTwist01").c_str()), dst.FindBone((cc + "UpperarmTwist02").c_str()) };
			side.foreTwist = { dst.FindBone((cc + "ForearmTwist01").c_str()), dst.FindBone((cc + "ForearmTwist02").c_str()) };
			side.valid = true;
			prof.valid = true;
		}
		return prof;
	}

	inline Mat3x4 FrameFromAxes(const Vec3f& primary, const Vec3f& secondary)
	{
		const Vec3f x = Normalize(primary, { 1.f, 0.f, 0.f });
		const Vec3f y = Normalize(secondary - x * Dot(secondary, x), { 0.f, 1.f, 0.f });
		const Vec3f z = Cross(x, y);
		Mat3x4 m;
		m.m[0][0] = x.x; m.m[0][1] = y.x; m.m[0][2] = z.x;
		m.m[1][0] = x.y; m.m[1][1] = y.y; m.m[1][2] = z.y;
		m.m[2][0] = x.z; m.m[2][1] = y.z; m.m[2][2] = z.z;
		return m;
	}

	inline Quatf RotationBetweenFrames(const Mat3x4& from, const Mat3x4& to)
	{
		return MatToQuat(MatMul(to, MatInvertRigid(from)));
	}

	inline bool RetargetViewArms(
		const UBXMModel& dst,
		const ViewArmProfile& prof,
		const Mat3x4* srcBones,
		int srcBoneCount,
		std::vector<Mat3x4>& outSkinning)
	{
		if (!prof.valid || !srcBones || srcBoneCount < prof.srcCount)
			return false;

		Mat3x4 hidden;
		for (int r = 0; r < 3; ++r)
			for (int c = 0; c < 4; ++c)
				hidden.m[r][c] = 0.f;
		outSkinning.assign(dst.bones.size(), hidden);

		bool any = false;
		for (const ViewArmSide& side : prof.side)
		{
			if (!side.valid)
				continue;

			std::array<Vec3f, VIEW_ARM_JOINTS> src;
			std::array<Vec3f, VIEW_ARM_JOINTS> bind;
			bool finite = true;
			for (int i = 0; i < VIEW_ARM_JOINTS; ++i)
			{
				finite &= IsFinite(srcBones[side.src[i]]);
				src[i] = srcBones[side.src[i]].Origin();
				bind[i] = dst.bones[side.dst[i]].bindWorldPos;
			}
			if (!finite || LengthSq(src[2] - src[1]) < 0.01f || LengthSq(src[1] - src[0]) < 0.01f)
				continue;

			const float k = side.scale;
			auto Set = [&](int bone, const Quatf& rot, const Vec3f& anchorBind, const Vec3f& anchorLive, const Vec3f& stretchAxis, float stretch) {
				if (bone < 0)
					return;
				Mat3x4 m = QuatPosToMat(rot, {});
				for (int c = 0; c < 3; ++c)
				{
					Vec3f column = Vec3f{ m.m[0][c], m.m[1][c], m.m[2][c] } * k;
					column += stretchAxis * (Dot(column, stretchAxis) * (stretch - 1.f));
					m.m[0][c] = column.x;
					m.m[1][c] = column.y;
					m.m[2][c] = column.z;
				}
				m.SetOrigin(anchorLive - MatTransformDir(m, anchorBind));
				outSkinning[bone] = m;
			};

			constexpr int kIndex = 3 + 3, kMiddle = 3 + 6, kRing = 3 + 9, kPinky = 3 + 12;
			const Quatf hand = RotationBetweenFrames(
				FrameFromAxes(bind[kMiddle] - bind[2], bind[kIndex] - bind[kPinky]),
				FrameFromAxes(src[kMiddle] - src[2], src[kIndex] - src[kPinky]));

			const Vec3f srcPalm = (src[kIndex] + src[kMiddle] + src[kRing] + src[kPinky]) * 0.25f;
			const Vec3f bindPalm = (bind[kIndex] + bind[kMiddle] + bind[kRing] + bind[kPinky]) * 0.25f;
			Vec3f wrist = srcPalm - QuatRotate(hand, bindPalm - bind[2]) * k;
			if (Length(wrist - src[2]) > Length(src[kMiddle] - src[2]) * 0.75f)
				wrist = src[2];

			const Vec3f upperDir = Normalize(src[1] - src[0]);
			const Vec3f foreDir = Normalize(src[2] - src[1]);
			const float upperBindLength = Length(bind[1] - bind[0]) * k;
			const float upperLength = std::max(upperBindLength, Length(src[1] - src[0]));
			const Vec3f elbow = wrist - foreDir * (Length(bind[2] - bind[1]) * k);
			const Vec3f shoulder = elbow - upperDir * upperLength;

			const Vec3f upperBindDir = Normalize(bind[1] - bind[0]);
			const Vec3f foreBindDir = Normalize(bind[2] - bind[1]);
			const Vec3f hingeBind = Normalize(Cross(upperBindDir, { 1.f, 0.f, 0.f }), { 0.f, 1.f, 0.f });
			const Vec3f hingeHand = QuatRotate(hand, hingeBind);
			const Vec3f hinge = Cross(upperDir, foreDir) + (hingeHand - upperDir * Dot(hingeHand, upperDir)) * 0.2f;
			const Quatf upper = RotationBetweenFrames(FrameFromAxes(upperBindDir, hingeBind), FrameFromAxes(upperDir, hinge));
			const Quatf foreElbow = QuatMul(QuatFromTwoVectors(QuatRotate(upper, foreBindDir), foreDir), upper);
			const Quatf foreWrist = QuatMul(QuatFromTwoVectors(QuatRotate(hand, foreBindDir), foreDir), hand);

			const float stretch = upperLength / std::max(0.1f, upperBindLength);
			for (int bone : { side.clavicle, side.dst[0], side.upperTwist[0], side.upperTwist[1] })
				Set(bone, upper, bind[0], shoulder, upperDir, stretch);
			Set(side.elbowShare, QuatSlerp(upper, foreElbow, 0.5f), bind[1], elbow, {}, 1.f);
			const Quatf foreNear = QuatSlerp(foreElbow, foreWrist, 0.15f);
			Set(side.dst[1], foreNear, bind[1], elbow, {}, 1.f);
			Set(side.foreTwist[0], foreNear, bind[1], elbow, {}, 1.f);
			Set(side.foreTwist[1], QuatSlerp(foreElbow, foreWrist, 0.75f), bind[1], elbow, {}, 1.f);
			Set(side.dst[2], hand, bind[2], wrist, {}, 1.f);

			for (int f = 0; f < 5; ++f)
			{
				const int root = 3 + f * 3;
				Vec3f joint = wrist + QuatRotate(hand, bind[root] - bind[2]) * k;
				Quatf parent = hand;
				for (int j = 0; j < 3; ++j)
				{
					const int i = root + j;
					const Vec3f bindSegment = j < 2 ? bind[i + 1] - bind[i] : bind[i] - bind[i - 1];
					const Vec3f liveSegment = j < 2 ? src[i + 1] - src[i] : MatTransformDir(srcBones[side.src[i]], side.tipAxis[f]);
					const Quatf rot = QuatMul(QuatFromTwoVectors(QuatRotate(parent, bindSegment), liveSegment), parent);
					Set(side.dst[i], rot, bind[i], joint, {}, 1.f);
					if (j < 2)
						joint += QuatRotate(rot, bindSegment) * k;
					parent = rot;
				}
			}
			any = true;
		}
		return any;
	}
}
