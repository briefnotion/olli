// The mail tool's own record of each email (<profile folder>/mail/records.json),
// kept apart from whatever Gmail stores - see DESIGN.md. Only the main thread
// touches it. Also here: turning raw header bytes into safe, readable text.
//
// Sender and subject are written by strangers: everything stored is valid
// UTF-8, has no control characters and is cut to a sensible length.

#pragma once

#include <nlohmann/json.hpp>

#include <algorithm>
#include <cctype>
#include <cerrno>
#include <ctime>
#include <map>
#include <set>
#include <string>
#include <vector>

#include <iconv.h>

namespace mail_records {
    using json = nlohmann::json;

    const long long KEEP_SECONDS = 30LL * 24 * 3600;
    const size_t KEEP_AT_MOST = 500;

    // Converts to UTF-8, putting '?' where a byte makes no sense.
    inline std::string to_utf8(const std::string& text, const std::string& charset)
    {
        iconv_t cd = iconv_open("UTF-8", charset.c_str());
        if (cd == reinterpret_cast<iconv_t>(-1)) cd = iconv_open("UTF-8", "UTF-8");
        if (cd == reinterpret_cast<iconv_t>(-1)) return "";
        std::string in = text;
        std::string out;
        char* from = in.data();
        size_t from_left = in.size();
        while (from_left > 0) {
            char buf[512];
            char* to = buf;
            size_t to_left = sizeof(buf);
            size_t rc = iconv(cd, &from, &from_left, &to, &to_left);
            out.append(buf, sizeof(buf) - to_left);
            if (rc == static_cast<size_t>(-1) && errno != E2BIG) {
                out += '?';
                ++from;
                --from_left;
            }
        }
        iconv_close(cd);
        return out;
    }

    inline std::string decode_base64(const std::string& in)
    {
        std::string out;
        unsigned int value = 0;
        int bits = 0;
        for (char c : in) {
            int d;
            if (c >= 'A' && c <= 'Z') d = c - 'A';
            else if (c >= 'a' && c <= 'z') d = c - 'a' + 26;
            else if (c >= '0' && c <= '9') d = c - '0' + 52;
            else if (c == '+') d = 62;
            else if (c == '/') d = 63;
            else continue;
            value = (value << 6) | static_cast<unsigned int>(d);
            bits += 6;
            if (bits >= 8) { bits -= 8; out += static_cast<char>((value >> bits) & 255); }
        }
        return out;
    }

    // The "Q" form of an encoded word.
    inline std::string decode_q(const std::string& in)
    {
        std::string out;
        for (size_t i = 0; i < in.size(); ++i) {
            if (in[i] == '_') out += ' ';
            else if (in[i] == '=' && i + 2 < in.size() && std::isxdigit(static_cast<unsigned char>(in[i + 1])) && std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
                out += static_cast<char>(std::stoi(in.substr(i + 1, 2), nullptr, 16));
                i += 2;
            } else out += in[i];
        }
        return out;
    }

    // A header value with its =?charset?B|Q?text?= words (RFC 2047) decoded.
    inline std::string decode_header(const std::string& value)
    {
        std::string out;
        std::string plain;           // text outside encoded words, not yet added
        bool after_word = false;
        auto add_plain = [&](bool word_follows) {
            // White space between two encoded words is not part of the text.
            bool only_space = plain.find_first_not_of(" \t") == std::string::npos;
            if (!(after_word && word_follows && only_space)) out += to_utf8(plain, "UTF-8");
            plain.clear();
        };
        size_t i = 0;
        while (i < value.size()) {
            if (value.compare(i, 2, "=?") == 0) {
                size_t q1 = value.find('?', i + 2);
                size_t q2 = q1 == std::string::npos ? q1 : value.find('?', q1 + 1);
                size_t end = q2 == std::string::npos ? q2 : value.find("?=", q2 + 1);
                if (end != std::string::npos && q2 == q1 + 2) {
                    std::string charset = value.substr(i + 2, q1 - i - 2);
                    charset = charset.substr(0, charset.find('*'));
                    // Only a plain charset name - never iconv's "//" options.
                    if (charset.find('/') != std::string::npos) charset = "UTF-8";
                    char kind = static_cast<char>(std::toupper(static_cast<unsigned char>(value[q1 + 1])));
                    std::string text = value.substr(q2 + 1, end - q2 - 1);
                    add_plain(true);
                    out += to_utf8(kind == 'B' ? decode_base64(text) : decode_q(text), charset);
                    after_word = true;
                    i = end + 2;
                    continue;
                }
            }
            plain += value[i++];
        }
        add_plain(false);
        return out;
    }

    // One line, no control characters, at most 200 bytes of whole characters.
    inline std::string tidy(const std::string& text)
    {
        std::string out;
        for (unsigned char c : text) out += (c < 32 || c == 127) ? ' ' : static_cast<char>(c);
        size_t first = out.find_first_not_of(' ');
        out = first == std::string::npos ? "" : out.substr(first, out.find_last_not_of(' ') - first + 1);
        if (out.size() > 200) {
            size_t cut = 200;
            while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
            out = out.substr(0, cut) + "...";
        }
        return out;
    }

    // The value of one header in a header block, folded lines joined.
    inline std::string header_value(const std::string& block, const std::string& name)
    {
        std::string value;
        bool in_it = false;
        size_t pos = 0;
        while (pos < block.size()) {
            size_t end = block.find('\n', pos);
            if (end == std::string::npos) end = block.size();
            std::string line = block.substr(pos, end - pos);
            pos = end + 1;
            if (!line.empty() && line.back() == '\r') line.pop_back();
            if (!line.empty() && (line[0] == ' ' || line[0] == '\t')) {
                if (in_it) value += line;
                continue;
            }
            if (in_it) break;
            if (line.size() > name.size() && line[name.size()] == ':' &&
                std::equal(name.begin(), name.end(), line.begin(), [](unsigned char a, unsigned char b) { return std::tolower(a) == std::tolower(b); })) {
                value = line.substr(name.size() + 1);
                in_it = true;
            }
        }
        return tidy(decode_header(value));
    }

    // Where the watcher thread has got to: what to fetch and what to re-check.
    struct CURSOR {
        long long uidvalidity = 0;
        long long next_uid = 0;      // 0: nothing recorded yet, start from "now"
        std::set<long long> uids;    // recorded mail still in the inbox
    };

    // What one look at the inbox found.
    struct SCAN {
        long long uidvalidity = 0;
        long long next_uid = 0;
        std::vector<json> fresh;                 // newly arrived: uid, from, subject, received, read
        std::vector<long long> checked;          // recorded uids asked about again
        std::map<long long, bool> still_there;   // those found, and whether read
    };

    inline long long number(const json& m, const char* key)
    {
        return m.contains(key) && m[key].is_number_integer() ? m[key].get<long long>() : 0;
    }
    inline bool flag(const json& m, const char* key, bool otherwise)
    {
        return m.contains(key) && m[key].is_boolean() ? m[key].get<bool>() : otherwise;
    }
    inline std::string text_of(const json& m, const char* key)
    {
        return m.contains(key) && m[key].is_string() ? m[key].get<std::string>() : "";
    }

    // The whole file. Fields this version does not know are left as they are.
    class RECORDS {
        public:
            void load(const json& file)
            {
                data_ = file.is_object() ? file : json::object();
                if (!data_.contains("messages") || !data_["messages"].is_array()) data_["messages"] = json::array();
            }

            const json& data() const { return data_; }

            CURSOR cursor() const
            {
                CURSOR c;
                c.uidvalidity = number(data_, "uidvalidity");
                c.next_uid = number(data_, "next_uid");
                for (const json& m : data_["messages"]) {
                    if (m.is_object() && flag(m, "in_inbox", true)) c.uids.insert(number(m, "uid"));
                }
                return c;
            }

            // True if the file needs saving.
            bool apply(const SCAN& scan)
            {
                if (scan.uidvalidity == 0) return false; // this look read no headers
                json before = data_;
                json& list = data_["messages"];
                if (number(data_, "uidvalidity") != scan.uidvalidity) list = json::array(); // ids were renumbered
                data_["version"] = 1;
                data_["uidvalidity"] = scan.uidvalidity;
                data_["next_uid"] = scan.next_uid;

                std::set<long long> checked(scan.checked.begin(), scan.checked.end());
                std::set<long long> known;
                for (json& m : list) {
                    if (!m.is_object()) continue;
                    long long uid = number(m, "uid");
                    known.insert(uid);
                    auto found = scan.still_there.find(uid);
                    if (found != scan.still_there.end()) m["read"] = found->second;
                    else if (checked.count(uid)) m["in_inbox"] = false; // archived or deleted
                }
                long long now = static_cast<long long>(std::time(nullptr));
                for (const json& fresh : scan.fresh) {
                    if (known.count(number(fresh, "uid"))) continue;
                    json m = fresh;
                    m["importance"] = "not_judged";
                    m["announced"] = nullptr;
                    m["in_inbox"] = true;
                    m["recorded"] = now;
                    list.push_back(m);
                }

                json kept = json::array();
                for (const json& m : list) {
                    if (m.is_object() && now - number(m, "recorded") < KEEP_SECONDS) kept.push_back(m);
                }
                if (kept.size() > KEEP_AT_MOST) kept.erase(kept.begin(), kept.begin() + static_cast<long>(kept.size() - KEEP_AT_MOST));
                list = kept;
                return data_ != before;
            }

            // Newest first. which: "new", "important", "important_not_announced" or "all".
            std::vector<json*> select(const std::string& which)
            {
                std::vector<json*> out;
                json& list = data_["messages"];
                for (auto it = list.rbegin(); it != list.rend(); ++it) {
                    json& m = *it;
                    if (!m.is_object()) continue;
                    bool here = flag(m, "in_inbox", true);
                    bool read = flag(m, "read", false);
                    bool told = m.contains("announced") && !m["announced"].is_null();
                    bool important = text_of(m, "importance") == "important";
                    bool match = which == "all"                     ? true
                               : which == "important"               ? important && here && !read
                               : which == "important_not_announced" ? important && !told
                                                                    : here && !read && !told; // new to me
                    if (match) out.push_back(&m);
                }
                return out;
            }

        private:
            json data_ = {{"messages", json::array()}};
    };
}
