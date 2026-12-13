// repl_pv.cpp — BasePart.ReplicationPV (schema tag 57) wire codec.
//
// The wire is bit-packed but every field group is a multiple of eight bits,
// so the native writer and reader stay byte-aligned between value members.
// Bit order is LSB-first, matching sub_391897E.  See repl_pv.h for the
// source functions and field mapping.
#include "solve/repl_pv.h"

#include <cmath>

namespace rbxclient {
namespace {

class BitReader {
public:
    BitReader(const uint8_t* d, size_t n) : d_(d), n_(n) {}

    bool bits(unsigned count, uint64_t& out) {
        if (count > 52)
            return false;
        if (pos_ + count > n_ * 8)
            return false;
        uint64_t v = 0;
        for (unsigned i = 0; i < count; ++i) {
            v |= uint64_t((d_[pos_ >> 3] >> (pos_ & 7)) & 1) << i;
            ++pos_;
        }
        out = v;
        return true;
    }

    bool signed_bits(unsigned count, int64_t& out) {
        uint64_t v = 0;
        if (!bits(count, v))
            return false;
        if (count == 0) {
            out = 0;
            return true;
        }
        const uint64_t sign = uint64_t(1) << (count - 1);
        out = int64_t((v ^ sign) - sign);
        return true;
    }

    size_t bit_pos() const { return pos_; }

private:
    const uint8_t* d_;
    size_t n_;
    size_t pos_ = 0;
};

// sub_6427536 / sub_5E7C2DE width selection from the 5-bit position exponent
// (0..31) or a 4-bit velocity exponent (0..15).  `ceil(code + 6.643856...)`
// is the native _mm_round_sd(..., 10) (round toward +infinity) expression.
unsigned block_bits(unsigned code) {
    const double rounded = std::ceil(double(code) + 6.643856189774724);
    if (rounded >= 44.0)
        return 52;
    if (rounded >= 36.0)
        return 44;
    if (rounded >= 28.0)
        return 36;
    if (rounded >= 20.0)
        return 28;
    if (rounded >= 12.0)
        return 20;
    return 12;
}

// sub_5E7D9AE: value = raw * 2^(exponent - bits + 1).
double dequantize(int64_t raw, unsigned exponent, unsigned bits) {
    return double(raw) * std::ldexp(1.0, int(exponent) - int(bits) + 1);
}

bool read_block(BitReader& br, unsigned exponent, ReplicationPVBlock& out,
                const char* what, std::string* err) {
    out = ReplicationPVBlock{};
    out.present = true;
    out.exponent = uint8_t(exponent);
    out.bits = uint8_t(block_bits(exponent));
    for (int i = 0; i < 3; ++i) {
        if (!br.signed_bits(out.bits, out.raw[i])) {
            if (err)
                *err = std::string("ReplicationPV: truncated ") + what +
                       " component " + std::to_string(i);
            return false;
        }
        out.value[i] =
            dequantize(out.raw[i], out.exponent, out.bits);
    }
    return true;
}

} // namespace

bool decodeReplicationPV(const uint8_t* d, size_t n, ReplicationPV& out,
                         size_t* used, std::string* err) {
    if (used)
        *used = 0;
    if (!d) {
        if (err)
            *err = "ReplicationPV: null payload";
        return false;
    }
    BitReader br(d, n);
    out = ReplicationPV{};
    uint64_t flags = 0;
    if (!br.bits(8, flags)) {
        if (err)
            *err = "ReplicationPV: missing flags byte";
        return false;
    }
    out.flags = uint8_t(flags);

    // Bit 0 = position absent (sub_6427536 zeroes the block without reading).
    if (!(out.flags & 0x01)) {
        uint64_t low = 0;
        if (!br.bits(4, low)) {
            if (err)
                *err = "ReplicationPV: truncated position exponent";
            return false;
        }
        const unsigned exponent = unsigned(((out.flags & 0x06) << 3) | low);
        if (!read_block(br, exponent, out.position, "position", err))
            return false;
    }

    // Bit 5 = first vector absent; bit 6 = second vector absent.  Each present
    // block starts with its own 4-bit exponent.
    if (!(out.flags & 0x20)) {
        uint64_t low = 0;
        if (!br.bits(4, low)) {
            if (err)
                *err = "ReplicationPV: truncated linear-velocity exponent";
            return false;
        }
        if (!read_block(br, unsigned(low), out.linear_velocity,
                        "linear-velocity", err))
            return false;
    }
    if (!(out.flags & 0x40)) {
        uint64_t low = 0;
        if (!br.bits(4, low)) {
            if (err)
                *err = "ReplicationPV: truncated angular-velocity exponent";
            return false;
        }
        if (!read_block(br, unsigned(low), out.angular_velocity,
                        "angular-velocity", err))
            return false;
    }

    // The orientation trailer is written with byte reads in sub_6427317, so
    // the preceding blocks must have ended on a byte boundary.
    if ((br.bit_pos() & 7) != 0) {
        if (err)
            *err = "ReplicationPV: bit-packed vectors do not end on a byte";
        return false;
    }
    const size_t trailer = br.bit_pos() / 8;
    const unsigned kind = (out.flags >> 3) & 3;
    out.orientation_kind = uint8_t(kind);
    size_t width = 0;
    switch (kind) {
    case 0:
        width = 0;
        break;
    case 1:
        width = 4;
        break;
    case 2:
        width = 5;
        break;
    case 3:
        width = 6;
        break;
    default:
        if (err)
            *err = "ReplicationPV: invalid orientation selector";
        return false;
    }
    if (trailer + width > n) {
        if (err)
            *err = "ReplicationPV: truncated orientation code";
        return false;
    }
    uint64_t code = 0;
    if (width != 0) {
        for (size_t i = 0; i < 4; ++i)
            code |= uint64_t(d[trailer + i]) << (8 * i);
        for (size_t i = 4; i < width; ++i)
            code |= uint64_t(d[trailer + i]) << (8 * i);
    }
    out.orientation_code = code;
    if (used)
        *used = trailer + width;
    return true;
}

namespace {

class BitWriter {
public:
    void write_bits(uint64_t val, unsigned count) {
        for (unsigned i = 0; i < count; ++i) {
            const size_t byte_idx = bit_pos_ >> 3;
            if (byte_idx >= buf_.size())
                buf_.push_back(0);
            if ((val >> i) & 1ULL)
                buf_[byte_idx] |= uint8_t(1u << (bit_pos_ & 7));
            ++bit_pos_;
        }
    }

    void write_signed(int64_t val, unsigned count) {
        const uint64_t mask = (count >= 64) ? ~0ULL : ((1ULL << count) - 1ULL);
        write_bits(static_cast<uint64_t>(val) & mask, count);
    }

    std::vector<uint8_t> finish() { return std::move(buf_); }

private:
    std::vector<uint8_t> buf_;
    size_t bit_pos_ = 0;
};

unsigned pick_exponent(double a, double b, double c, unsigned max_exp) {
    const double m = std::fmax(std::fabs(a), std::fmax(std::fabs(b), std::fabs(c)));
    unsigned exp = 0;
    if (m >= 0.5) {
        int e = 0;
        std::frexp(m, &e); // m = frac * 2^e, frac in [0.5, 1)
        exp = e > 0 ? unsigned(e) : 0u;
    }
    if (exp > max_exp) exp = max_exp;
    while (exp < max_exp) {
        const unsigned bits = block_bits(exp);
        const int64_t limit = (int64_t(1) << (bits - 1)) - 1;
        const double inv_scale = std::ldexp(1.0, int(bits) - 1 - int(exp));
        if (std::fabs(a) * inv_scale <= double(limit) - 0.5 &&
            std::fabs(b) * inv_scale <= double(limit) - 0.5 &&
            std::fabs(c) * inv_scale <= double(limit) - 0.5)
            break;
        ++exp;
    }
    return exp;
}

void write_block(BitWriter& bw, unsigned exp, double a, double b, double c) {
    const unsigned bits = block_bits(exp);
    const int64_t limit = (int64_t(1) << (bits - 1)) - 1;
    const double inv_scale = std::ldexp(1.0, int(bits) - 1 - int(exp));
    const double vals[3] = {a, b, c};
    for (int i = 0; i < 3; ++i) {
        double q = std::llround(vals[i] * inv_scale);
        if (q > double(limit)) q = double(limit);
        if (q < -double(limit)) q = -double(limit);
        bw.write_signed(static_cast<int64_t>(q), bits);
    }
}

} // namespace

std::vector<uint8_t> encodeReplicationPV(double x, double y, double z,
                                         bool has_linvel,
                                         double vx, double vy, double vz) {
    const unsigned pos_exp = pick_exponent(x, y, z, 31);
    // flags:
    //   bit 0 = 0 (position present)
    //   bit 1..2 = (pos_exp >> 4) & 3 (high bits of 5-bit position exponent)
    //   bit 3..4 = 0 (identity orientation, 0-byte trailer)
    //   bit 5 = linear_velocity absent (1 if !has_linvel)
    //   bit 6 = 1 (angular_velocity absent)
    uint8_t flags = uint8_t((((pos_exp >> 4) & 0x03u) << 1) | 0x40u);
    if (!has_linvel)
        flags |= 0x20u;

    BitWriter bw;
    bw.write_bits(flags, 8);
    bw.write_bits(pos_exp & 0x0Fu, 4);
    write_block(bw, pos_exp, x, y, z);

    if (has_linvel) {
        const unsigned vel_exp = pick_exponent(vx, vy, vz, 15);
        bw.write_bits(vel_exp & 0x0Fu, 4);
        write_block(bw, vel_exp, vx, vy, vz);
    }
    return bw.finish();
}

} // namespace rbxclient
