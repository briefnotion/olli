// The readable text of an email, from the start of its raw form - what the
// importance question is asked about. It is held in memory only, never saved.

#pragma once

#include "mail_records.hpp"

#include <string>
#include <vector>

namespace mail_body {
    const size_t MOST_TEXT = 4000;

    inline std::string lower(std::string s)
    {
        for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
        return s;
    }

    // The raw (not yet tidied) value of a header, folded lines joined.
    inline std::string raw_header(const std::string& block, const std::string& name)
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
            if (!line.empty() && (line[0] == ' ' || line[0] == '\t')) { if (in_it) value += line; continue; }
            if (in_it) break;
            if (lower(line).compare(0, name.size() + 1, lower(name) + ":") == 0) { value = line.substr(name.size() + 1); in_it = true; }
        }
        return value;
    }

    // name="value" or name=value out of a Content-Type.
    inline std::string parameter(const std::string& value, const std::string& name)
    {
        size_t at = lower(value).find(name + "=");
        if (at == std::string::npos) return "";
        at += name.size() + 1;
        if (at < value.size() && value[at] == '"') {
            size_t end = value.find('"', at + 1);
            return value.substr(at + 1, end == std::string::npos ? std::string::npos : end - at - 1);
        }
        size_t end = value.find_first_of("; \t", at);
        return value.substr(at, end == std::string::npos ? std::string::npos : end - at);
    }

    inline std::string decode_quoted_printable(const std::string& in)
    {
        std::string out;
        for (size_t i = 0; i < in.size(); ++i) {
            if (in[i] != '=') { out += in[i]; continue; }
            if (i + 2 < in.size() && std::isxdigit(static_cast<unsigned char>(in[i + 1])) && std::isxdigit(static_cast<unsigned char>(in[i + 2]))) {
                out += static_cast<char>(std::stoi(in.substr(i + 1, 2), nullptr, 16));
                i += 2;
            } else if (i + 1 < in.size() && (in[i + 1] == '\r' || in[i + 1] == '\n')) {
                i += (in[i + 1] == '\r' && i + 2 < in.size() && in[i + 2] == '\n') ? 2 : 1; // a soft line break
            } else out += '=';
        }
        return out;
    }

    // Drops tags, scripts and styles.
    inline std::string strip_html(const std::string& html)
    {
        std::string low = lower(html);
        std::string out;
        size_t i = 0;
        while (i < html.size()) {
            if (html[i] != '<') { out += html[i++]; continue; }
            const char* skip = low.compare(i, 7, "<script") == 0 ? "</script" : low.compare(i, 6, "<style") == 0 ? "</style" : nullptr;
            size_t from = skip ? low.find(skip, i) : i;
            size_t end = from == std::string::npos ? from : html.find('>', from);
            if (end == std::string::npos) break;
            i = end + 1;
            out += ' ';
        }
        return out;
    }

    // Finds the first plain-text and HTML parts.
    inline void walk(const std::string& part, int depth, std::string& plain, std::string& html)
    {
        size_t split = part.find("\r\n\r\n");
        size_t skip = 4;
        if (split == std::string::npos) { split = part.find("\n\n"); skip = 2; }
        if (split == std::string::npos) return;
        std::string headers = part.substr(0, split);
        std::string body = part.substr(split + skip);
        std::string type = raw_header(headers, "Content-Type");
        std::string kind = lower(type);
        if (kind.find("multipart/") != std::string::npos) {
            std::string boundary = parameter(type, "boundary");
            if (boundary.empty() || depth > 4) return;
            std::string mark = "--" + boundary;
            size_t at = body.find(mark);
            for (int n = 0; at != std::string::npos && n < 20; ++n) {
                size_t start = body.find('\n', at);
                if (body.compare(at + mark.size(), 2, "--") == 0 || start == std::string::npos) break;
                size_t next = body.find(mark, start); // the text may be cut off: take the rest
                walk(body.substr(start + 1, next == std::string::npos ? next : next - start - 1), depth + 1, plain, html);
                at = next;
            }
            return;
        }
        if (!kind.empty() && kind.find("text/") == std::string::npos) return; // attachments
        if (lower(raw_header(headers, "Content-Disposition")).find("attachment") != std::string::npos) return;
        std::string encoding = lower(raw_header(headers, "Content-Transfer-Encoding"));
        if (encoding.find("base64") != std::string::npos) body = mail_records::decode_base64(body);
        else if (encoding.find("quoted-printable") != std::string::npos) body = decode_quoted_printable(body);
        std::string charset = parameter(type, "charset");
        if (charset.empty() || charset.find('/') != std::string::npos) charset = "UTF-8";
        std::string text = mail_records::to_utf8(body, charset);
        std::string& into = kind.find("text/html") != std::string::npos ? html : plain;
        if (into.empty()) into = text;
    }

    // Plain text (or HTML without its tags), single-spaced and cut short.
    inline std::string readable_text(const std::string& raw)
    {
        std::string plain;
        std::string html;
        walk(raw, 0, plain, html);
        std::string text = !plain.empty() ? plain : strip_html(html);
        std::string out;
        for (unsigned char c : text) {
            bool space = c < 33 || c == 127;
            if (!space) out += static_cast<char>(c);
            else if (!out.empty() && out.back() != ' ') out += ' ';
        }
        if (out.size() > MOST_TEXT) {
            size_t cut = MOST_TEXT;
            while (cut > 0 && (static_cast<unsigned char>(out[cut]) & 0xC0) == 0x80) --cut;
            out = out.substr(0, cut);
        }
        return out;
    }
}
