// Included by gs_cpu_backend.cpp inside its strict floating-point region.
//
// The batched triangle path eight pixels at a time. It writes what DrawTriangle's scalar path writes: the same
// interpolation in the same order, the same texels, the same integer combine and blend. Two things make it
// faster beyond the lanes: a chunk whose pixels all fail the depth test never samples its texture, and colour and
// depth are read and written a swizzled column at a time instead of a word at a time.
//
// It covers 32/24-bit colour with 32/24-bit depth; anything else, and batches that log what they overwrite, stay
// on the scalar path.

struct GSCpuBackend::TriangleSetup
{
    uint32_t stateId = 0u;
    bool valid = false;
    bool supported = false;
    const GSDrawState *state = nullptr;
    PixelPipeline pipe{};
    TextureSampler sampler{};
    // Texture addressing: a page holds texPageW x texPageH texels, placed by texTable.
    const uint16_t *texTable = nullptr;
    uint32_t texPageWShift = 0, texPageHShift = 0, texPageRowPages = 0, texBasePage = 0, texPixelsShift = 0;
    uint32_t texBitsShift = 0, texBitOffset = 0, texMask = 0;
    enum class Convert : uint8_t { Clut, Direct32, Direct24, Direct16 } convert = Convert::Clut;
    bool alphaTest = false, dateTest = false;
    uint32_t colorKeep = 0u; // bits FBMSK and the format protect
    uint32_t depthMask = 0u; // bits depth writes change; 0 when ZMSK is set
};

namespace
{
    // The gathers below read 32 bits per 16-bit entry, so the tables they use end with padding.
    const uint16_t *paddedPageTable(uint32_t psm)
    {
        static const std::array<std::vector<uint16_t>, 4> tables = []()
        {
            std::array<std::vector<uint16_t>, 4> out;
            const uint32_t formats[4] = {GS_PSM_CT32, GS_PSM_CT16, GS_PSM_T8, GS_PSM_T4};
            for (int i = 0; i < 4; ++i)
            {
                uint32_t entries = 0;
                const uint16_t *table = GSMem::TexturePageTable(formats[i], entries);
                out[i].assign(table, table + entries);
                out[i].resize(entries + 8u, 0u);
            }
            return out;
        }();
        switch (psm)
        {
        case GS_PSM_CT16: return tables[1].data();
        case GS_PSM_T8: return tables[2].data();
        case GS_PSM_T4: return tables[3].data();
        default: return tables[0].data();
        }
    }

    PS2_FORCE_INLINE __m256i clampByte8(__m256i v)
    {
        return _mm256_min_epi32(_mm256_max_epi32(v, _mm256_setzero_si256()), _mm256_set1_epi32(255));
    }

    // std::lround for values from 0 up, then clampU8.
    PS2_FORCE_INLINE __m256i roundByte8(__m256 v)
    {
        const __m256i whole = _mm256_cvttps_epi32(v);
        const __m256 rest = _mm256_sub_ps(v, _mm256_cvtepi32_ps(whole));
        const __m256i up = _mm256_castps_si256(_mm256_cmp_ps(rest, _mm256_set1_ps(0.5f), _CMP_GE_OQ));
        return clampByte8(_mm256_sub_epi32(whole, up));
    }

    PS2_FORCE_INLINE __m256i wrap8(__m256i c, int size, uint8_t mode, uint16_t regionMin, uint16_t regionMax)
    {
        switch (mode & 3u)
        {
        case 0:
            return _mm256_and_si256(c, _mm256_set1_epi32(size - 1));
        case 1:
            return _mm256_min_epi32(_mm256_max_epi32(c, _mm256_setzero_si256()), _mm256_set1_epi32(size - 1));
        case 2:
            return _mm256_min_epi32(_mm256_max_epi32(c, _mm256_set1_epi32(regionMin)), _mm256_set1_epi32(regionMax));
        default:
            return _mm256_or_si256(_mm256_and_si256(c, _mm256_set1_epi32(regionMin)), _mm256_set1_epi32(regionMax));
        }
    }

    // Double depth to the low 32 bits of its integer part, as static_cast<u32>(z + 0.5) gives.
    PS2_FORCE_INLINE __m128i depth4(__m256d z)
    {
        const __m256d whole = _mm256_round_pd(_mm256_add_pd(z, _mm256_set1_pd(0.5)), _MM_FROUND_TO_ZERO | _MM_FROUND_NO_EXC);
        const __m256i bits = _mm256_castpd_si256(_mm256_add_pd(whole, _mm256_set1_pd(6755399441055744.0)));
        return _mm256_castsi256_si128(_mm256_permutevar8x32_epi32(bits, _mm256_setr_epi32(0, 2, 4, 6, 0, 2, 4, 6)));
    }

    // Eight pixels of a row, x a multiple of 8, lie in one 64-byte column of a 32-bit page: words 0 1 4 5 8 9 12 13
    // on even rows and the ones between on odd rows.
    PS2_FORCE_INLINE __m256i loadColumn(const uint8_t *column, bool odd)
    {
        const __m256i a = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(column));
        const __m256i b = _mm256_loadu_si256(reinterpret_cast<const __m256i *>(column + 32));
        return _mm256_permute4x64_epi64(odd ? _mm256_unpackhi_epi64(a, b) : _mm256_unpacklo_epi64(a, b), 0xD8);
    }

    PS2_FORCE_INLINE void storeColumn(uint8_t *column, bool odd, __m256i value)
    {
        __m256i *lo = reinterpret_cast<__m256i *>(column);
        __m256i *hi = reinterpret_cast<__m256i *>(column + 32);
        const __m256i a = _mm256_permute4x64_epi64(value, 0x50);
        const __m256i b = _mm256_permute4x64_epi64(value, 0xFA);
        if (odd)
        {
            _mm256_storeu_si256(lo, _mm256_blend_epi32(_mm256_loadu_si256(lo), a, 0xCC));
            _mm256_storeu_si256(hi, _mm256_blend_epi32(_mm256_loadu_si256(hi), b, 0xCC));
        }
        else
        {
            _mm256_storeu_si256(lo, _mm256_blend_epi32(_mm256_loadu_si256(lo), a, 0x33));
            _mm256_storeu_si256(hi, _mm256_blend_epi32(_mm256_loadu_si256(hi), b, 0x33));
        }
    }

    // Lanes where the TEST register's alpha comparison passes.
    PS2_FORCE_INLINE __m256i alphaPasses8(uint64_t test, __m256i a)
    {
        const __m256i ref = _mm256_set1_epi32(static_cast<int>((test >> 4) & 0xFFu));
        const __m256i ones = _mm256_set1_epi32(-1);
        switch ((test >> 1) & 7u)
        {
        case 0: return _mm256_setzero_si256();
        case 2: return _mm256_cmpgt_epi32(ref, a);
        case 3: return _mm256_xor_si256(_mm256_cmpgt_epi32(a, ref), ones);
        case 4: return _mm256_cmpeq_epi32(a, ref);
        case 5: return _mm256_xor_si256(_mm256_cmpgt_epi32(ref, a), ones);
        case 6: return _mm256_cmpgt_epi32(a, ref);
        case 7: return _mm256_xor_si256(_mm256_cmpeq_epi32(a, ref), ones);
        default: return ones;
        }
    }
}

void GSCpuBackend::PrepareTriangleSetup(TriangleSetup &s, const GSDrawState &state, const RasterContext &raster)
{
    s.valid = true;
    s.stateId = raster.stateId;
    s.state = &state;
    s.supported = false;
    const auto &ctx = state.context;
    const uint32_t fpsm = ctx.frame.psm;
    const uint32_t zpsm = ctx.zbuf.psm;
    if ((fpsm != GS_PSM_CT32 && fpsm != GS_PSM_CT24) || (zpsm != GS_PSM_Z32 && zpsm != GS_PSM_Z24) ||
        m_vramSize != GSMem::MEMORY_SIZE)
        return;
    s.pipe = MakePixelPipeline(state, raster);
    s.colorKeep = ctx.frame.fbmsk | (fpsm == GS_PSM_CT24 ? 0xFF000000u : 0u);
    s.depthMask = ctx.zbuf.zmask ? 0u : (zpsm == GS_PSM_Z24 ? 0x00FFFFFFu : 0xFFFFFFFFu);
    s.alphaTest = (ctx.test & 1u) != 0u;
    s.dateTest = ((ctx.test >> 14) & 1u) != 0u && fpsm == GS_PSM_CT32;
    if (state.prim.tme)
    {
        s.sampler = MakeTextureSampler(state, *raster.cache, raster.clut);
        const auto &tex = ctx.tex0;
        using Convert = TriangleSetup::Convert;
        s.texBitOffset = 0u;
        uint32_t layout = GS_PSM_CT32;
        switch (tex.psm)
        {
        case GS_PSM_CT32: s.convert = Convert::Direct32; s.texMask = 0xFFFFFFFFu; break;
        case GS_PSM_CT24: s.convert = Convert::Direct24; s.texMask = 0x00FFFFFFu; break;
        case GS_PSM_CT16: s.convert = Convert::Direct16; s.texMask = 0xFFFFu; layout = GS_PSM_CT16; break;
        case GS_PSM_T8: s.convert = Convert::Clut; s.texMask = 0xFFu; layout = GS_PSM_T8; break;
        case GS_PSM_T4: s.convert = Convert::Clut; s.texMask = 0xFu; layout = GS_PSM_T4; break;
        case GS_PSM_T8H: s.convert = Convert::Clut; s.texMask = 0xFFu; s.texBitOffset = 24u; break;
        case GS_PSM_T4HL: s.convert = Convert::Clut; s.texMask = 0xFu; s.texBitOffset = 24u; break;
        case GS_PSM_T4HH: s.convert = Convert::Clut; s.texMask = 0xFu; s.texBitOffset = 28u; break;
        default: return;
        }
        if (s.convert == Convert::Clut && !s.sampler.clut)
            return;
        switch (layout)
        {
        case GS_PSM_CT16: s.texPageWShift = 6u; s.texPageHShift = 6u; s.texBitsShift = 4u; break;
        case GS_PSM_T8: s.texPageWShift = 7u; s.texPageHShift = 6u; s.texBitsShift = 3u; break;
        case GS_PSM_T4: s.texPageWShift = 7u; s.texPageHShift = 7u; s.texBitsShift = 2u; break;
        default: s.texPageWShift = 6u; s.texPageHShift = 5u; s.texBitsShift = 5u; break;
        }
        s.texPixelsShift = s.texPageWShift + s.texPageHShift;
        s.texPageRowPages = (static_cast<uint32_t>(tex.tbw) * 64u) >> s.texPageWShift;
        s.texBasePage = tex.tbp0 / 32u;
        s.texTable = paddedPageTable(layout) + (static_cast<size_t>(tex.tbp0 % 32u) << s.texPixelsShift);
    }
    s.supported = true;
}

bool GSCpuBackend::DrawTriangleAvx2(const GSPrimitiveBatch &batch, const RasterContext &raster)
{
    if (!raster.setup || raster.undo || raster.trackReads)
        return false;
    TriangleSetup &s = *raster.setup;
    if (!s.valid || s.stateId != raster.stateId)
        PrepareTriangleSetup(s, batch.state, raster);
    if (!s.supported)
        return false;

    const GSDrawState &state = *s.state;
    const auto &ctx = state.context;
    const PixelPipeline &pipe = s.pipe;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const GSVertex &v2 = batch.vertices[2];
    const float ofx = static_cast<float>(ctx.xyoffset.ofx >> 4);
    const float ofy = static_cast<float>(ctx.xyoffset.ofy >> 4);
    const float fx0 = v0.x - ofx, fy0 = v0.y - ofy;
    const float fx1 = v1.x - ofx, fy1 = v1.y - ofy;
    const float fx2 = v2.x - ofx, fy2 = v2.y - ofy;

    const int minX = clampInt(static_cast<int>(std::floor(std::min({fx0, fx1, fx2}))), ctx.scissor.x0, ctx.scissor.x1);
    const int maxX = clampInt(static_cast<int>(std::ceil(std::max({fx0, fx1, fx2}))), ctx.scissor.x0, ctx.scissor.x1);
    const int minY = clampInt(static_cast<int>(std::floor(std::min({fy0, fy1, fy2}))), ctx.scissor.y0, ctx.scissor.y1);
    const int maxY = clampInt(static_cast<int>(std::ceil(std::max({fy0, fy1, fy2}))), ctx.scissor.y0, ctx.scissor.y1);
    const int rowFirst = raster.firstRow(minY);
    const int rowLast = raster.lastRow(maxY);
    if (rowFirst > rowLast)
        return true;
    const float A0 = fy1 - fy2, B0 = fx2 - fx1;
    const float A1 = fy2 - fy0, B1 = fx0 - fx2;
    const float denom = A0 * (fx0 - fx2) + B0 * (fy0 - fy2);
    if (std::fabs(denom) < 0.001f)
        return true;
    const float winding = (denom < 0.0f) ? -1.0f : 1.0f;
    const float invAbsDenom = 1.0f / std::fabs(denom);

    const __m256 vWinding = _mm256_set1_ps(winding);
    const __m256 vInv = _mm256_set1_ps(invAbsDenom);
    const __m256 vA0 = _mm256_set1_ps(A0), vA1 = _mm256_set1_ps(A1);
    const __m256 vFx2 = _mm256_set1_ps(fx2);
    const __m256 vMinusEps = _mm256_set1_ps(-1.0e-4f);
    const __m256 vOne = _mm256_set1_ps(1.0f);
    const __m256 lane = _mm256_setr_ps(0.5f, 1.5f, 2.5f, 3.5f, 4.5f, 5.5f, 6.5f, 7.5f);
    const __m256i laneIndex = _mm256_setr_epi32(0, 1, 2, 3, 4, 5, 6, 7);
    const __m256i vMinX = _mm256_set1_epi32(minX - 1), vMaxX = _mm256_set1_epi32(maxX + 1);
    const __m256i signBit = _mm256_set1_epi32(static_cast<int>(0x80000000u));
    const __m256i byteMask = _mm256_set1_epi32(0xFF);
    const __m256i zero = _mm256_setzero_si256();
    const __m256i ones = _mm256_set1_epi32(-1);

    auto weigh = [](float a, float b, float c, __m256 w0, __m256 w1, __m256 w2)
    {
        return _mm256_add_ps(_mm256_add_ps(_mm256_mul_ps(_mm256_set1_ps(a), w0), _mm256_mul_ps(_mm256_set1_ps(b), w1)),
                             _mm256_mul_ps(_mm256_set1_ps(c), w2));
    };
    auto weighByte = [&](uint8_t a, uint8_t b, uint8_t c, __m256 w0, __m256 w1, __m256 w2)
    {
        return clampByte8(_mm256_cvttps_epi32(weigh(static_cast<float>(a), static_cast<float>(b), static_cast<float>(c), w0, w1, w2)));
    };

    const bool testsDepth = pipe.ztestMethod >= 2u;
    const bool needsDepth = testsDepth || s.depthMask != 0u;
    const bool wide = maxX - minX >= 48;
    const uint32_t memoryMask = GSMem::MEMORY_SIZE - 1u;
    const auto *colorTable = GSMem::PageTableC32[pipe.fbp % 32u].data();
    const auto *depthTable = GSMem::PageTableZ32[pipe.zbp % 32u].data();

    uint64_t testedPixels = 0u, insidePixels = 0u, writtenPixels = 0u;
    int lastX = -1, lastY = -1;
    for (int y = rowFirst; y <= rowLast; ++y)
    {
        const float py = static_cast<float>(y) + 0.5f;
        int x0 = minX, x1 = maxX;
        if (wide)
        {
            // Columns worth testing, with room for rounding; the per-pixel test below decides coverage.
            const double scale = static_cast<double>(winding) * static_cast<double>(invAbsDenom);
            const double e0a = A0 * scale, e0b = (static_cast<double>(B0) * (static_cast<double>(py) - fy2) - static_cast<double>(A0) * fx2) * scale;
            const double e1a = A1 * scale, e1b = (static_cast<double>(B1) * (static_cast<double>(py) - fy2) - static_cast<double>(A1) * fx2) * scale;
            const double e2a = -(e0a + e1a), e2b = 1.0 - e0b - e1b;
            auto clip = [&](double a, double b)
            {
                // Slack for the float weights' error, which grows with their size near the edge.
                const double threshold = -2.0e-3 - b;
                if (std::fabs(a) < 1.0e-9)
                    return;
                const double boundary = threshold / a - 0.5;
                if (!(std::fabs(boundary) < 1.0e8))
                    return;
                if (a > 0.0)
                    x0 = std::max(x0, static_cast<int>(std::floor(boundary)) - 2);
                else
                    x1 = std::min(x1, static_cast<int>(std::ceil(boundary)) + 2);
            };
            clip(e0a, e0b);
            clip(e1a, e1b);
            clip(e2a, e2b);
            if (x0 > x1)
                continue;
        }
        testedPixels += static_cast<uint64_t>(x1 - x0 + 1);

        const __m256 rowB0 = _mm256_set1_ps(B0 * (py - fy2));
        const __m256 rowB1 = _mm256_set1_ps(B1 * (py - fy2));
        const bool odd = (y & 1) != 0;
        const uint32_t uy = static_cast<uint32_t>(y);
        const uint32_t colorRowPage = pipe.fbp / 32u + (uy / 32u) * pipe.fbw;
        const uint32_t depthRowPage = pipe.zbp / 32u + (uy / 32u) * pipe.fbw;
        const uint16_t *colorRow = colorTable[(uy & 31u) & ~1u].data();
        const uint16_t *depthRow = depthTable[(uy & 31u) & ~1u].data();

        for (int x = x0 & ~7; x <= x1; x += 8)
        {
            const __m256 dx = _mm256_sub_ps(_mm256_add_ps(_mm256_set1_ps(static_cast<float>(x)), lane), vFx2);
            const __m256 w0 = _mm256_mul_ps(_mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(vA0, dx), rowB0), vWinding), vInv);
            const __m256 w1 = _mm256_mul_ps(_mm256_mul_ps(_mm256_add_ps(_mm256_mul_ps(vA1, dx), rowB1), vWinding), vInv);
            const __m256 w2 = _mm256_sub_ps(_mm256_sub_ps(vOne, w0), w1);
            const __m256i xs = _mm256_add_epi32(_mm256_set1_epi32(x), laneIndex);
            __m256i alive = _mm256_and_si256(_mm256_cmpgt_epi32(xs, vMinX), _mm256_cmpgt_epi32(vMaxX, xs));
            alive = _mm256_and_si256(alive, _mm256_castps_si256(_mm256_and_ps(
                                                _mm256_and_ps(_mm256_cmp_ps(w0, vMinusEps, _CMP_NLT_UQ), _mm256_cmp_ps(w1, vMinusEps, _CMP_NLT_UQ)),
                                                _mm256_cmp_ps(w2, vMinusEps, _CMP_NLT_UQ))));
            const uint32_t covered = static_cast<uint32_t>(_mm256_movemask_ps(_mm256_castsi256_ps(alive)));
            if (covered == 0u)
                continue;
            insidePixels += static_cast<uint64_t>(_mm_popcnt_u32(covered));
            lastX = x + 31 - static_cast<int>(_lzcnt_u32(covered));
            lastY = y;
            if (pipe.ztestMethod == 0u)
                continue;

            const uint32_t ux = static_cast<uint32_t>(x);
            uint8_t *depthColumn = nullptr;
            __m256i z = zero, oldDepth = zero;
            if (needsDepth)
            {
                const __m256d z0 = _mm256_set1_pd(v0.z), z1 = _mm256_set1_pd(v1.z), z2 = _mm256_set1_pd(v2.z);
                auto half = [&](__m128 a, __m128 b, __m128 c)
                {
                    return depth4(_mm256_add_pd(_mm256_add_pd(_mm256_mul_pd(z0, _mm256_cvtps_pd(a)), _mm256_mul_pd(z1, _mm256_cvtps_pd(b))),
                                                _mm256_mul_pd(z2, _mm256_cvtps_pd(c))));
                };
                z = _mm256_inserti128_si256(
                    _mm256_castsi128_si256(half(_mm256_castps256_ps128(w0), _mm256_castps256_ps128(w1), _mm256_castps256_ps128(w2))),
                    half(_mm256_extractf128_ps(w0, 1), _mm256_extractf128_ps(w1, 1), _mm256_extractf128_ps(w2, 1)), 1);
                depthColumn = m_vram + ((((depthRowPage + ux / 64u) * 2048u + depthRow[ux & 63u]) * 4u) & memoryMask);
                oldDepth = loadColumn(depthColumn, odd);
                if (testsDepth)
                {
                    const __m256i stored = pipe.zpsm == GS_PSM_Z24 ? _mm256_and_si256(oldDepth, _mm256_set1_epi32(0x00FFFFFF)) : oldDepth;
                    const __m256i a = _mm256_xor_si256(z, signBit), b = _mm256_xor_si256(stored, signBit);
                    alive = pipe.ztestMethod == 3u ? _mm256_and_si256(alive, _mm256_cmpgt_epi32(a, b))
                                                   : _mm256_andnot_si256(_mm256_cmpgt_epi32(b, a), alive);
                    if (_mm256_testz_si256(alive, alive))
                        continue;
                }
            }

            __m256i r, g, b, a;
            if (state.prim.iip)
            {
                r = weighByte(v0.r, v1.r, v2.r, w0, w1, w2);
                g = weighByte(v0.g, v1.g, v2.g, w0, w1, w2);
                b = weighByte(v0.b, v1.b, v2.b, w0, w1, w2);
                a = weighByte(v0.a, v1.a, v2.a, w0, w1, w2);
            }
            else
            {
                r = _mm256_set1_epi32(v2.r);
                g = _mm256_set1_epi32(v2.g);
                b = _mm256_set1_epi32(v2.b);
                a = _mm256_set1_epi32(v2.a);
            }

            if (state.prim.tme)
            {
                const TextureSampler &t = s.sampler;
                __m256 texU, texV;
                if (state.prim.fst)
                {
                    const __m256i low16 = _mm256_set1_epi32(0xFFFF);
                    const __m256 sixteenth = _mm256_set1_ps(1.0f / 16.0f);
                    texU = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_and_si256(_mm256_cvttps_epi32(weigh(v0.u, v1.u, v2.u, w0, w1, w2)), low16)), sixteenth);
                    texV = _mm256_mul_ps(_mm256_cvtepi32_ps(_mm256_and_si256(_mm256_cvttps_epi32(weigh(v0.v, v1.v, v2.v, w0, w1, w2)), low16)), sixteenth);
                }
                else
                {
                    __m256 q = weigh(v0.q, v1.q, v2.q, w0, w1, w2);
                    const __m256 absQ = _mm256_andnot_ps(_mm256_set1_ps(-0.0f), q);
                    q = _mm256_blendv_ps(vOne, q, _mm256_cmp_ps(absQ, _mm256_set1_ps(1.0e-8f), _CMP_GT_OQ));
                    const __m256 invQ = _mm256_div_ps(vOne, q);
                    texU = _mm256_mul_ps(_mm256_mul_ps(weigh(v0.s, v1.s, v2.s, w0, w1, w2), invQ), _mm256_set1_ps(static_cast<float>(t.texW)));
                    texV = _mm256_mul_ps(_mm256_mul_ps(weigh(v0.t, v1.t, v2.t, w0, w1, w2), invQ), _mm256_set1_ps(static_cast<float>(t.texH)));
                }

                const __m256i pageXMask = _mm256_set1_epi32((1 << s.texPageWShift) - 1);
                const __m256i pageYMask = _mm256_set1_epi32((1 << s.texPageHShift) - 1);
                const __m128i pageWShift = _mm_cvtsi32_si128(static_cast<int>(s.texPageWShift));
                const __m128i pageHShift = _mm_cvtsi32_si128(static_cast<int>(s.texPageHShift));
                const __m128i pixelsShift = _mm_cvtsi32_si128(static_cast<int>(s.texPixelsShift));
                const __m128i bitsShift = _mm_cvtsi32_si128(static_cast<int>(s.texBitsShift));
                const __m256i rowPages = _mm256_set1_epi32(static_cast<int>(s.texPageRowPages));
                const __m256i basePage = _mm256_set1_epi32(static_cast<int>(s.texBasePage));
                const __m256i wordMask = _mm256_set1_epi32(static_cast<int>(memoryMask & ~3u));
                const __m256i texelMask = _mm256_set1_epi32(static_cast<int>(s.texMask));
                const __m256i bitOffset = _mm256_set1_epi32(static_cast<int>(s.texBitOffset));
                // The parts of a texel's address that depend on one axis only.
                auto pageOfRow = [&](__m256i v) { return _mm256_add_epi32(basePage, _mm256_mullo_epi32(_mm256_srl_epi32(v, pageHShift), rowPages)); };
                auto indexOfRow = [&](__m256i v) { return _mm256_sll_epi32(_mm256_and_si256(v, pageYMask), pageWShift); };
                auto texel = [&](__m256i u, __m256i rowPage, __m256i rowIndex)
                {
                    const __m256i index = _mm256_add_epi32(rowIndex, _mm256_and_si256(u, pageXMask));
                    const __m256i placed = _mm256_and_si256(_mm256_mask_i32gather_epi32(zero, reinterpret_cast<const int *>(s.texTable), index, alive, 2),
                                                            _mm256_set1_epi32(0xFFFF));
                    const __m256i page = _mm256_add_epi32(rowPage, _mm256_srl_epi32(u, pageWShift));
                    const __m256i address = _mm256_add_epi32(_mm256_sll_epi32(page, pixelsShift), placed);
                    // Pixel address to a byte offset (the low bits pick the lane inside the 32-bit word).
                    const __m256i bits = _mm256_add_epi32(_mm256_sll_epi32(address, bitsShift), bitOffset);
                    const __m256i word = _mm256_and_si256(_mm256_srli_epi32(bits, 3), wordMask);
                    const __m256i raw = _mm256_mask_i32gather_epi32(zero, reinterpret_cast<const int *>(m_vram), word, alive, 1);
                    const __m256i value = _mm256_and_si256(_mm256_srlv_epi32(raw, _mm256_and_si256(bits, _mm256_set1_epi32(31))), texelMask);
                    using Convert = TriangleSetup::Convert;
                    switch (s.convert)
                    {
                    case Convert::Clut:
                        return _mm256_mask_i32gather_epi32(zero, reinterpret_cast<const int *>(t.clut), value, alive, 4);
                    case Convert::Direct32:
                        return value;
                    case Convert::Direct24:
                    {
                        __m256i alpha = _mm256_set1_epi32(static_cast<int>(static_cast<uint32_t>(state.texa.ta0) << 24));
                        if (state.texa.aem)
                            alpha = _mm256_andnot_si256(_mm256_cmpeq_epi32(value, zero), alpha);
                        return _mm256_or_si256(value, alpha);
                    }
                    default:
                    {
                        alignas(32) uint32_t texels[8];
                        _mm256_store_si256(reinterpret_cast<__m256i *>(texels), value);
                        for (uint32_t &one : texels)
                            one = applyTexa(state.texa, GS_PSM_CT16, Rgba5551ToRgba8888(one));
                        return _mm256_load_si256(reinterpret_cast<const __m256i *>(texels));
                    }
                    }
                };

                __m256i tr, tg, tb, ta;
                if (t.linear)
                {
                    const __m256 half = _mm256_set1_ps(0.5f);
                    const __m256 su = _mm256_sub_ps(texU, half), sv = _mm256_sub_ps(texV, half);
                    const __m256i u0 = _mm256_cvttps_epi32(_mm256_floor_ps(su)), v0i = _mm256_cvttps_epi32(_mm256_floor_ps(sv));
                    const __m256 fu = _mm256_sub_ps(su, _mm256_cvtepi32_ps(u0)), fv = _mm256_sub_ps(sv, _mm256_cvtepi32_ps(v0i));
                    const __m256i one = _mm256_set1_epi32(1);
                    const __m256i ua = wrap8(u0, t.texW, t.wrapU, t.minU, t.maxU), ub = wrap8(_mm256_add_epi32(u0, one), t.texW, t.wrapU, t.minU, t.maxU);
                    const __m256i va = wrap8(v0i, t.texH, t.wrapV, t.minV, t.maxV), vb = wrap8(_mm256_add_epi32(v0i, one), t.texH, t.wrapV, t.minV, t.maxV);
                    const __m256i pa = pageOfRow(va), ia = indexOfRow(va), pb = pageOfRow(vb), ib = indexOfRow(vb);
                    const __m256i c00 = texel(ua, pa, ia), c10 = texel(ub, pa, ia), c01 = texel(ua, pb, ib), c11 = texel(ub, pb, ib);
                    auto channel = [&](int shift)
                    {
                        const __m128i n = _mm_cvtsi32_si128(shift);
                        auto part = [&](__m256i c) { return _mm256_cvtepi32_ps(_mm256_and_si256(_mm256_srl_epi32(c, n), byteMask)); };
                        const __m256 p00 = part(c00), p01 = part(c01);
                        const __m256 top = _mm256_add_ps(p00, _mm256_mul_ps(_mm256_sub_ps(part(c10), p00), fu));
                        const __m256 bottom = _mm256_add_ps(p01, _mm256_mul_ps(_mm256_sub_ps(part(c11), p01), fu));
                        return roundByte8(_mm256_add_ps(top, _mm256_mul_ps(_mm256_sub_ps(bottom, top), fv)));
                    };
                    tr = channel(0);
                    tg = channel(8);
                    tb = channel(16);
                    ta = channel(24);
                }
                else
                {
                    const __m256i u = wrap8(_mm256_cvttps_epi32(texU), t.texW, t.wrapU, t.minU, t.maxU);
                    const __m256i v = wrap8(_mm256_cvttps_epi32(texV), t.texH, t.wrapV, t.minV, t.maxV);
                    const __m256i c = texel(u, pageOfRow(v), indexOfRow(v));
                    tr = _mm256_and_si256(c, byteMask);
                    tg = _mm256_and_si256(_mm256_srli_epi32(c, 8), byteMask);
                    tb = _mm256_and_si256(_mm256_srli_epi32(c, 16), byteMask);
                    ta = _mm256_srli_epi32(c, 24);
                }

                // combineTexture
                const bool textureHasAlpha = ctx.tex0.tcc != 0u;
                auto modulate = [&](__m256i tex, __m256i shade) { return _mm256_srai_epi32(_mm256_mullo_epi16(tex, shade), 7); };
                switch (ctx.tex0.tfx)
                {
                case 0:
                    r = clampByte8(modulate(tr, r));
                    g = clampByte8(modulate(tg, g));
                    b = clampByte8(modulate(tb, b));
                    a = textureHasAlpha ? clampByte8(modulate(ta, a)) : a;
                    break;
                case 2:
                case 3:
                    r = clampByte8(_mm256_add_epi32(modulate(tr, r), a));
                    g = clampByte8(_mm256_add_epi32(modulate(tg, g), a));
                    b = clampByte8(_mm256_add_epi32(modulate(tb, b), a));
                    if (textureHasAlpha)
                        a = ctx.tex0.tfx == 2u ? clampByte8(_mm256_add_epi32(ta, a)) : ta;
                    break;
                default:
                    r = tr;
                    g = tg;
                    b = tb;
                    a = textureHasAlpha ? ta : a;
                    break;
                }
            }

            if (pipe.fge)
            {
                const __m256i fog = weighByte(v0.fog, v1.fog, v2.fog, w0, w1, w2);
                const __m256i inverse = _mm256_sub_epi32(byteMask, fog);
                auto applyFog = [&](__m256i c, uint8_t fogColor)
                {
                    return _mm256_and_si256(_mm256_add_epi32(_mm256_srli_epi32(_mm256_mullo_epi32(fog, c), 8),
                                                             _mm256_srli_epi32(_mm256_mullo_epi32(inverse, _mm256_set1_epi32(fogColor)), 8)),
                                            byteMask);
                };
                r = applyFog(r, state.fogR);
                g = applyFog(g, state.fogG);
                b = applyFog(b, state.fogB);
            }

            // What each lane may write: colour bits and depth.
            __m256i colorMask = alive, depthLanes = alive;
            if (s.alphaTest)
            {
                const __m256i pass = alphaPasses8(ctx.test, a);
                switch ((ctx.test >> 12) & 3u)
                {
                case 1:
                    depthLanes = _mm256_and_si256(alive, pass);
                    break;
                case 2:
                    colorMask = _mm256_and_si256(alive, pass);
                    break;
                case 3:
                    depthLanes = _mm256_and_si256(alive, pass);
                    if (pipe.fpsm == GS_PSM_CT32)
                        colorMask = _mm256_and_si256(alive, _mm256_or_si256(pass, _mm256_set1_epi32(0x00FFFFFF)));
                    break;
                default:
                    colorMask = depthLanes = _mm256_and_si256(alive, pass);
                    break;
                }
            }
            uint8_t *colorColumn = m_vram + ((((colorRowPage + ux / 64u) * 2048u + colorRow[ux & 63u]) * 4u) & memoryMask);
            const __m256i old = loadColumn(colorColumn, odd);
            if (s.dateTest)
            {
                __m256i set = _mm256_srai_epi32(old, 31);
                if (((ctx.test >> 15) & 1u) == 0u)
                    set = _mm256_xor_si256(set, ones);
                colorMask = _mm256_and_si256(colorMask, set);
                depthLanes = _mm256_and_si256(depthLanes, set);
            }
            if (raster.stats)
                writtenPixels += static_cast<uint64_t>(_mm_popcnt_u32(static_cast<uint32_t>(
                    _mm256_movemask_ps(_mm256_castsi256_ps(_mm256_or_si256(_mm256_slli_epi32(colorMask, 8), depthLanes))))));

            if (!_mm256_testz_si256(colorMask, colorMask))
            {
                if (state.prim.abe)
                {
                    const __m256i dr = _mm256_and_si256(old, byteMask);
                    const __m256i dg = _mm256_and_si256(_mm256_srli_epi32(old, 8), byteMask);
                    const __m256i db = _mm256_and_si256(_mm256_srli_epi32(old, 16), byteMask);
                    const __m256i alpha = pipe.csel == 0u   ? a
                                          : pipe.csel == 1u ? (pipe.fpsm == GS_PSM_CT24 ? _mm256_set1_epi32(0x80) : _mm256_srli_epi32(old, 24))
                                                            : _mm256_set1_epi32(pipe.fix);
                    auto pick = [&](uint8_t sel, __m256i cs, __m256i cd) { return sel == 0u ? cs : sel == 1u ? cd : zero; };
                    auto blend = [&](__m256i cs, __m256i cd)
                    {
                        const __m256i difference = _mm256_sub_epi32(pick(pipe.asel, cs, cd), pick(pipe.bsel, cs, cd));
                        return clampByte8(_mm256_add_epi32(_mm256_srai_epi32(_mm256_mullo_epi32(difference, alpha), 7), pick(pipe.dsel, cs, cd)));
                    };
                    const __m256i br = blend(r, dr), bg = blend(g, dg), bb = blend(b, db);
                    if (state.pabe)
                    {
                        const __m256i blends = _mm256_cmpgt_epi32(a, _mm256_set1_epi32(0x7F));
                        r = _mm256_blendv_epi8(r, br, blends);
                        g = _mm256_blendv_epi8(g, bg, blends);
                        b = _mm256_blendv_epi8(b, bb, blends);
                    }
                    else
                    {
                        r = br;
                        g = bg;
                        b = bb;
                    }
                }
                if (pipe.fbaSetsAlpha)
                    a = _mm256_or_si256(a, _mm256_set1_epi32(0x80));
                const __m256i pixel = _mm256_or_si256(_mm256_or_si256(r, _mm256_slli_epi32(g, 8)),
                                                      _mm256_or_si256(_mm256_slli_epi32(b, 16), _mm256_slli_epi32(a, 24)));
                const __m256i mask = _mm256_andnot_si256(_mm256_set1_epi32(static_cast<int>(s.colorKeep)), colorMask);
                storeColumn(colorColumn, odd, _mm256_or_si256(_mm256_and_si256(mask, pixel), _mm256_andnot_si256(mask, old)));
            }
            if (s.depthMask != 0u)
            {
                const __m256i mask = _mm256_and_si256(depthLanes, _mm256_set1_epi32(static_cast<int>(s.depthMask)));
                storeColumn(depthColumn, odd, _mm256_or_si256(_mm256_and_si256(mask, z), _mm256_andnot_si256(mask, oldDepth)));
            }
        }
    }

    if (lastY >= 0 && state.prim.tme && raster.trace)
    {
        raster.trace->primitive = raster.primitive;
        raster.trace->y = lastY;
        raster.trace->x = lastX;
        raster.trace->sampled = true;
        raster.trace->pageUnread = true;
    }
    if (raster.stats)
    {
        raster.stats->boxPixels += testedPixels;
        raster.stats->insidePixels += insidePixels;
        raster.stats->writtenPixels += writtenPixels;
        if (state.prim.tme)
            raster.stats->texSamples += insidePixels;
        if (static_cast<uint64_t>(maxY - minY + 1) * static_cast<uint64_t>(maxX - minX + 1) >= 65536u)
        {
            raster.stats->bigBoxPixels += testedPixels;
            raster.stats->bigInsidePixels += insidePixels;
        }
    }
    return true;
}

// Samples the texel of one pixel of a triangle again, through the band's page cache, so the cache ends on the page
// a sequential draw would leave there.
void GSCpuBackend::ReadTriangleTexel(const GSPrimitiveBatch &batch, const RasterContext &raster, int x, int y)
{
    const GSDrawState &state = batch.state;
    const GSVertex &v0 = batch.vertices[0];
    const GSVertex &v1 = batch.vertices[1];
    const GSVertex &v2 = batch.vertices[2];
    const float ofx = static_cast<float>(state.context.xyoffset.ofx >> 4);
    const float ofy = static_cast<float>(state.context.xyoffset.ofy >> 4);
    const float fx0 = v0.x - ofx, fy0 = v0.y - ofy;
    const float fx1 = v1.x - ofx, fy1 = v1.y - ofy;
    const float fx2 = v2.x - ofx, fy2 = v2.y - ofy;
    const float denom = (fy1 - fy2) * (fx0 - fx2) + (fx2 - fx1) * (fy0 - fy2);
    const float winding = (denom < 0.0f) ? -1.0f : 1.0f;
    const float invAbsDenom = 1.0f / std::fabs(denom);
    const float px = static_cast<float>(x) + 0.5f, py = static_cast<float>(y) + 0.5f;
    const float w0 = (((fy1 - fy2) * (px - fx2) + (fx2 - fx1) * (py - fy2)) * winding) * invAbsDenom;
    const float w1 = (((fy2 - fy0) * (px - fx2) + (fx0 - fx2) * (py - fy2)) * winding) * invAbsDenom;
    const float w2 = 1.0f - w0 - w1;
    const TextureSampler sampler = MakeTextureSampler(state, *raster.cache, raster.clut);
    if (state.prim.fst)
        SampleTexture(sampler, 0.0f, 0.0f, 1.0f, static_cast<uint16_t>(v0.u * w0 + v1.u * w1 + v2.u * w2),
                      static_cast<uint16_t>(v0.v * w0 + v1.v * w1 + v2.v * w2));
    else
        SampleTexture(sampler, v0.s * w0 + v1.s * w1 + v2.s * w2, v0.t * w0 + v1.t * w1 + v2.t * w2,
                      v0.q * w0 + v1.q * w1 + v2.q * w2, 0u, 0u);
}
