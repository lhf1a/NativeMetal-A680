// SPDX-License-Identifier: BSD-2-Clause-Patent
// Shared Mesa VFD formats, included inside each generation's private namespace.
enum a6xx_format map_vertex_format(uint32_t vfmt, bool &is_float_out, uint32_t &writemask_out,
                                   enum a3xx_color_swap &swap_out) {
    is_float_out = true;
    writemask_out = 0xFu;
    swap_out = WZYX;
    switch (vfmt) {
        case NM_VTX_FMT_FLOAT:             writemask_out = 0x1u; return FMT6_32_FLOAT;
        case NM_VTX_FMT_FLOAT2:            writemask_out = 0x3u; return FMT6_32_32_FLOAT;
        case NM_VTX_FMT_FLOAT3:            writemask_out = 0x7u; return FMT6_32_32_32_FLOAT;
        case NM_VTX_FMT_FLOAT4:            writemask_out = 0xFu; return FMT6_32_32_32_32_FLOAT;
        case NM_VTX_FMT_UCHAR4_NORM:       writemask_out = 0xFu; return FMT6_8_8_8_8_UNORM;
        case NM_VTX_FMT_UCHAR4_NORM_BGRA:  writemask_out = 0xFu; swap_out = WXYZ; return FMT6_8_8_8_8_UNORM;
        case NM_VTX_FMT_HALF:              writemask_out = 0x1u; return FMT6_16_FLOAT;
        case NM_VTX_FMT_HALF2:             writemask_out = 0x3u; return FMT6_16_16_FLOAT;
        case NM_VTX_FMT_HALF3:             writemask_out = 0x7u; return FMT6_16_16_16_FLOAT;
        case NM_VTX_FMT_HALF4:             writemask_out = 0xFu; return FMT6_16_16_16_16_FLOAT;
        case NM_VTX_FMT_UCHAR:             is_float_out = false; writemask_out = 0x1u; return FMT6_8_UINT;
        case NM_VTX_FMT_UCHAR_NORM:        writemask_out = 0x1u; return FMT6_8_UNORM;
        case NM_VTX_FMT_UCHAR2:            is_float_out = false; writemask_out = 0x3u; return FMT6_8_8_UINT;
        case NM_VTX_FMT_UCHAR2_NORM:       writemask_out = 0x3u; return FMT6_8_8_UNORM;
        case NM_VTX_FMT_UCHAR3:            is_float_out = false; writemask_out = 0x7u; return FMT6_8_8_8_UINT;
        case NM_VTX_FMT_UCHAR3_NORM:       writemask_out = 0x7u; return FMT6_8_8_8_UNORM;
        case NM_VTX_FMT_UCHAR4:            is_float_out = false; writemask_out = 0xFu; return FMT6_8_8_8_8_UINT;
        case NM_VTX_FMT_CHAR:              is_float_out = false; writemask_out = 0x1u; return FMT6_8_SINT;
        case NM_VTX_FMT_CHAR_NORM:         writemask_out = 0x1u; return FMT6_8_SNORM;
        case NM_VTX_FMT_CHAR2:             is_float_out = false; writemask_out = 0x3u; return FMT6_8_8_SINT;
        case NM_VTX_FMT_CHAR2_NORM:        writemask_out = 0x3u; return FMT6_8_8_SNORM;
        case NM_VTX_FMT_CHAR3:             is_float_out = false; writemask_out = 0x7u; return FMT6_8_8_8_SINT;
        case NM_VTX_FMT_CHAR3_NORM:        writemask_out = 0x7u; return FMT6_8_8_8_SNORM;
        case NM_VTX_FMT_CHAR4:             is_float_out = false; writemask_out = 0xFu; return FMT6_8_8_8_8_SINT;
        case NM_VTX_FMT_CHAR4_NORM:        writemask_out = 0xFu; return FMT6_8_8_8_8_SNORM;
        case NM_VTX_FMT_USHORT:            is_float_out = false; writemask_out = 0x1u; return FMT6_16_UINT;
        case NM_VTX_FMT_USHORT_NORM:       writemask_out = 0x1u; return FMT6_16_UNORM;
        case NM_VTX_FMT_USHORT2:           is_float_out = false; writemask_out = 0x3u; return FMT6_16_16_UINT;
        case NM_VTX_FMT_USHORT2_NORM:      writemask_out = 0x3u; return FMT6_16_16_UNORM;
        case NM_VTX_FMT_USHORT3:           is_float_out = false; writemask_out = 0x7u; return FMT6_16_16_16_UINT;
        case NM_VTX_FMT_USHORT3_NORM:      writemask_out = 0x7u; return FMT6_16_16_16_UNORM;
        case NM_VTX_FMT_USHORT4:           is_float_out = false; writemask_out = 0xFu; return FMT6_16_16_16_16_UINT;
        case NM_VTX_FMT_USHORT4_NORM:      writemask_out = 0xFu; return FMT6_16_16_16_16_UNORM;
        case NM_VTX_FMT_SHORT:             is_float_out = false; writemask_out = 0x1u; return FMT6_16_SINT;
        case NM_VTX_FMT_SHORT_NORM:        writemask_out = 0x1u; return FMT6_16_SNORM;
        case NM_VTX_FMT_SHORT2:            is_float_out = false; writemask_out = 0x3u; return FMT6_16_16_SINT;
        case NM_VTX_FMT_SHORT2_NORM:       writemask_out = 0x3u; return FMT6_16_16_SNORM;
        case NM_VTX_FMT_SHORT3:            is_float_out = false; writemask_out = 0x7u; return FMT6_16_16_16_SINT;
        case NM_VTX_FMT_SHORT3_NORM:       writemask_out = 0x7u; return FMT6_16_16_16_SNORM;
        case NM_VTX_FMT_SHORT4:            is_float_out = false; writemask_out = 0xFu; return FMT6_16_16_16_16_SINT;
        case NM_VTX_FMT_SHORT4_NORM:       writemask_out = 0xFu; return FMT6_16_16_16_16_SNORM;
        case NM_VTX_FMT_INT:               is_float_out = false; writemask_out = 0x1u; return FMT6_32_SINT;
        case NM_VTX_FMT_INT2:              is_float_out = false; writemask_out = 0x3u; return FMT6_32_32_SINT;
        case NM_VTX_FMT_INT3:              is_float_out = false; writemask_out = 0x7u; return FMT6_32_32_32_SINT;
        case NM_VTX_FMT_INT4:              is_float_out = false; writemask_out = 0xFu; return FMT6_32_32_32_32_SINT;
        case NM_VTX_FMT_UINT:              is_float_out = false; writemask_out = 0x1u; return FMT6_32_UINT;
        case NM_VTX_FMT_UINT2:             is_float_out = false; writemask_out = 0x3u; return FMT6_32_32_UINT;
        case NM_VTX_FMT_UINT3:             is_float_out = false; writemask_out = 0x7u; return FMT6_32_32_32_UINT;
        case NM_VTX_FMT_UINT4:             is_float_out = false; writemask_out = 0xFu; return FMT6_32_32_32_32_UINT;
        case NM_VTX_FMT_UINT1010102_NORM:  writemask_out = 0xFu; return FMT6_10_10_10_2_UNORM;
        case NM_VTX_FMT_INT1010102_NORM:   writemask_out = 0xFu; return FMT6_10_10_10_2_SNORM;
        default:
            writemask_out = 0u;
            return FMT6_NONE;
    }
}
