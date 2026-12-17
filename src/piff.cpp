#include "piff.hpp"

#include <stdexcept>
#include <vector>

namespace mmrl {

namespace {

void range_check(long long v, long long lo, unsigned long long hi, const char *what) {
    if (v < lo || (v > 0 && static_cast<unsigned long long>(v) > hi))
        throw std::runtime_error(std::string("the Smooth Streaming ") + what + " is out of range");
}

std::string u8(long long v) {
    range_check(v, 0, 0xFF, "header field");
    return std::string(1, static_cast<char>(v));
}

std::string u16(long long v) {
    range_check(v, 0, 0xFFFF, "header field");
    std::string out(2, '\0');
    out[0] = static_cast<char>((v >> 8) & 0xFF);
    out[1] = static_cast<char>(v & 0xFF);
    return out;
}

std::string s16(long long v) {
    range_check(v, -32768, 32767, "header field");
    return u16(v & 0xFFFF);
}

std::string u32(unsigned long long v) {
    std::string out(4, '\0');
    for (int i = 0; i < 4; ++i) out[static_cast<std::size_t>(i)] = static_cast<char>((v >> (24 - 8 * i)) & 0xFF);
    return out;
}

std::string u32_checked(long long v, const char *what) {
    range_check(v, 0, 0xFFFFFFFFull, what);
    return u32(static_cast<unsigned long long>(v));
}

std::string s32(long long v) { return u32(static_cast<unsigned long long>(v) & 0xFFFFFFFFull); }

std::string u64(unsigned long long v) { return u32(v >> 32) + u32(v & 0xFFFFFFFFull); }

std::string u64_checked(long long v, const char *what) {
    range_check(v, 0, ~0ull, what);
    return u64(static_cast<unsigned long long>(v));
}

/* struct '>Hxx' and '>Bx': the value, then zero padding. */
std::string u1616(long long v) { return u16(v) + std::string(2, '\0'); }
std::string s1616(long long v) { return s16(v) + std::string(2, '\0'); }
std::string s88(long long v) {
    range_check(v, -128, 127, "header field");
    return std::string(1, static_cast<char>(v & 0xFF)) + std::string(1, '\0');
}

std::string box(const char *type, const std::string &payload) {
    if (payload.size() > 0xFFFFFFF0ull) throw std::runtime_error("the Smooth Streaming header is too large");
    return u32(8 + payload.size()) + std::string(type, 4) + payload;
}

std::string full_box(const char *type, int version, unsigned flags, const std::string &payload) {
    return box(type, u8(version) + u32(flags).substr(1) + payload);
}

std::string unity_matrix() {
    std::string row = s32(0x10000) + s32(0) + s32(0) + s32(0);
    return row + row + s32(0x40000000);
}

std::string unhex(const std::string &hex) {
    if (hex.size() % 2) throw std::runtime_error("the Smooth Streaming codec data is not valid hex");
    std::string out;
    for (std::size_t i = 0; i < hex.size(); i += 2) {
        int v = 0;
        for (int k = 0; k < 2; ++k) {
            char c = hex[i + static_cast<std::size_t>(k)];
            int d = c >= '0' && c <= '9' ? c - '0' : c >= 'a' && c <= 'f' ? c - 'a' + 10 : c >= 'A' && c <= 'F' ? c - 'A' + 10 : -1;
            if (d < 0) throw std::runtime_error("the Smooth Streaming codec data is not valid hex");
            v = v * 16 + d;
        }
        out += static_cast<char>(v);
    }
    return out;
}

/* bytes.split(b'\x00\x00\x00\x01') */
std::vector<std::string> split_start_codes(const std::string &data) {
    static const std::string code("\0\0\0\1", 4);
    std::vector<std::string> parts;
    std::size_t start = 0;
    for (;;) {
        std::size_t at = data.find(code, start);
        if (at == std::string::npos) {
            parts.push_back(data.substr(start));
            return parts;
        }
        parts.push_back(data.substr(start, at - start));
        start = at + code.size();
    }
}

}  // namespace

std::string piff_header(const IsmParams &params, std::uint32_t track_id, std::uint64_t creation_time) {
    const std::string &type = params.stream_type;
    const std::string &fourcc = params.fourcc;
    if (type != "audio" && type != "video" && type != "text")
        throw std::runtime_error("unknown Smooth Streaming stream type");
    const std::string &language = params.language;
    if (language.size() < 3) throw std::runtime_error("the Smooth Streaming language code is too short");
    for (int i = 0; i < 3; ++i) {
        if (static_cast<unsigned char>(language[static_cast<std::size_t>(i)]) >= 0x80)
            throw std::runtime_error("the Smooth Streaming language code is not ASCII");
    }
    /* yt-dlp ORs the three letters' offsets from '`'; anything outside 0..65535 is rejected by u16 below. */
    long long lang;
    {
        long long l0 = static_cast<unsigned char>(language[0]) - 0x60, l1 = static_cast<unsigned char>(language[1]) - 0x60,
                  l2 = static_cast<unsigned char>(language[2]) - 0x60;
        lang = (l0 * 1024) | (l1 * 32) | l2;
    }

    std::string out = box("ftyp", std::string("isml") + u32(1) + "piff" + "iso2");

    std::string mvhd = u64(creation_time) + u64(creation_time) + u32_checked(params.timescale, "timescale") +
                       u64_checked(params.duration, "duration") + s1616(1) + s88(1) + u16(0) + u32(0) + u32(0) +
                       unity_matrix();
    for (int i = 0; i < 6; ++i) mvhd += u32(0);
    mvhd += u32(0xFFFFFFFFull);
    std::string moov = full_box("mvhd", 1, 0, mvhd);

    std::string tkhd = u64(creation_time) + u64(creation_time) + u32(track_id) + u32(0) +
                       u64_checked(params.duration, "duration") + u32(0) + u32(0) + s16(0) + s16(0) +
                       s88(type == "audio" ? 1 : 0) + u16(0) + unity_matrix() + u1616(params.width) + u1616(params.height);
    std::string trak = full_box("tkhd", 1, 0x1 | 0x2 | 0x4, tkhd);

    std::string mdhd = u64(creation_time) + u64(creation_time) + u32_checked(params.timescale, "timescale") +
                       u64_checked(params.duration, "duration") + u16(lang) + u16(0);
    std::string mdia = full_box("mdhd", 1, 0, mdhd);

    std::string hdlr = u32(0);
    std::string media_header;
    if (type == "audio") {
        hdlr += "soun" + u32(0) + u32(0) + u32(0) + std::string("SoundHandler", 12) + std::string(1, '\0');
        media_header = full_box("smhd", 0, 0, s88(0) + u16(0));
    } else if (type == "video") {
        hdlr += "vide" + u32(0) + u32(0) + u32(0) + std::string("VideoHandler", 12) + std::string(1, '\0');
        media_header = full_box("vmhd", 0, 1, u16(0) + u16(0) + u16(0) + u16(0));
    } else {
        hdlr += "subt" + u32(0) + u32(0) + u32(0) + std::string("SubtitleHandler", 15) + std::string(1, '\0');
        media_header = full_box("sthd", 0, 0, std::string());
    }
    mdia += full_box("hdlr", 0, 0, hdlr);

    std::string minf = media_header;
    minf += box("dinf", full_box("dref", 0, 0, u32(1) + full_box("url ", 0, 1, std::string())));

    std::string entry = std::string(6, '\0') + u16(1);
    std::string sample_entry;
    if (type == "audio") {
        entry += u32(0) + u32(0) + u16(params.channels) + u16(params.bits_per_sample) + u16(0) + u16(0) +
                 u1616(params.sampling_rate);
        if (fourcc == "AACL") sample_entry = box("mp4a", entry);
        else if (fourcc == "EC-3") sample_entry = box("ec-3", entry);
        else throw std::runtime_error("unsupported Smooth Streaming audio codec " + fourcc);
    } else if (type == "video") {
        entry += u16(0) + u16(0) + u32(0) + u32(0) + u32(0) + u16(params.width) + u16(params.height) + u1616(0x48) +
                 u1616(0x48) + u32(0) + u16(1) + std::string(32, '\0') + u16(0x18) + s16(-1);
        std::string codec_private = unhex(params.codec_private_data);
        if (fourcc != "H264" && fourcc != "AVC1")
            throw std::runtime_error("unsupported Smooth Streaming video codec " + fourcc);
        std::vector<std::string> parts = split_start_codes(codec_private);
        if (parts.size() != 3) throw std::runtime_error("the Smooth Streaming codec data needs one SPS and one PPS");
        const std::string &sps = parts[1], &pps = parts[2];
        long long nal = params.nal_unit_length_field - 1;
        std::string avcc = u8(1) + sps.substr(sps.empty() ? 0 : 1, 3) + u8(0xFC | nal) + u8(1) +
                           u16(static_cast<long long>(sps.size())) + sps + u8(1) +
                           u16(static_cast<long long>(pps.size())) + pps;
        if (nal < 0) throw std::runtime_error("the Smooth Streaming NAL unit length is out of range");
        entry += box("avcC", avcc);
        sample_entry = box("avc1", entry);
    } else {
        if (fourcc != "TTML") throw std::runtime_error("unsupported Smooth Streaming text codec " + fourcc);
        entry += std::string("http://www.w3.org/ns/ttml", 25) + std::string(3, '\0');
        sample_entry = box("stpp", entry);
    }

    std::string stbl = full_box("stsd", 0, 0, u32(1) + sample_entry);
    stbl += full_box("stts", 0, 0, u32(0));
    stbl += full_box("stsc", 0, 0, u32(0));
    stbl += full_box("stco", 0, 0, u32(0));
    minf += box("stbl", stbl);
    mdia += box("minf", minf);
    trak += box("mdia", mdia);
    moov += box("trak", trak);

    std::string mvex = full_box("mehd", 1, 0, u64_checked(params.duration, "duration"));
    mvex += full_box("trex", 0, 0, u32(track_id) + u32(1) + u32(0) + u32(0) + u32(0));
    moov += box("mvex", mvex);
    out += box("moov", moov);
    return out;
}

std::optional<std::uint32_t> ism_track_id(std::string_view data) {
    static const char *const path[] = {"moof", "traf", "tfhd"};
    for (int depth = 0; depth < 3; ++depth) {
        bool found = false;
        std::size_t p = 0;
        while (p + 8 <= data.size()) {
            auto byte = [&](std::size_t i) { return static_cast<unsigned long long>(static_cast<unsigned char>(data[i])); };
            unsigned long long size = (byte(p) << 24) | (byte(p + 1) << 16) | (byte(p + 2) << 8) | byte(p + 3);
            if (size < 8 || size > data.size() - p) return std::nullopt;
            if (data.substr(p + 4, 4) == path[depth]) {
                data = data.substr(p + 8, static_cast<std::size_t>(size - 8));
                found = true;
                break;
            }
            p += static_cast<std::size_t>(size);
        }
        if (!found) return std::nullopt;
    }
    if (data.size() < 8) return std::nullopt;
    auto b = [&](std::size_t i) { return static_cast<std::uint32_t>(static_cast<unsigned char>(data[i])); };
    return (b(4) << 24) | (b(5) << 16) | (b(6) << 8) | b(7);
}

}  // namespace mmrl
