#include "json.h"

#include <cstdlib>
#include <cstring>

namespace fs51 {

namespace {

class Parser {
 public:
  explicit Parser(const std::string& text) : text_(text) {}

  bool parse(JsonValue& out) {
    skipWhitespace();
    if (!parseValue(out)) return false;
    skipWhitespace();
    return pos_ == text_.size();
  }

 private:
  const std::string& text_;
  size_t pos_ = 0;

  void skipWhitespace() {
    while (pos_ < text_.size()) {
      char c = text_[pos_];
      if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
        ++pos_;
      } else if (static_cast<unsigned char>(c) == 0xEF && pos_ + 2 < text_.size() &&
                 static_cast<unsigned char>(text_[pos_ + 1]) == 0xBB &&
                 static_cast<unsigned char>(text_[pos_ + 2]) == 0xBF) {
        pos_ += 3;  // UTF-8 BOM
      } else {
        break;
      }
    }
  }

  bool consume(char expected) {
    if (pos_ < text_.size() && text_[pos_] == expected) {
      ++pos_;
      return true;
    }
    return false;
  }

  static void appendUtf8(std::string& out, unsigned int code) {
    if (code <= 0x7F) {
      out.push_back(static_cast<char>(code));
    } else if (code <= 0x7FF) {
      out.push_back(static_cast<char>(0xC0 | (code >> 6)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code <= 0xFFFF) {
      out.push_back(static_cast<char>(0xE0 | (code >> 12)));
      out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (code >> 18)));
      out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
  }

  bool parseHex4(unsigned int& value) {
    if (pos_ + 4 > text_.size()) return false;
    value = 0;
    for (int i = 0; i < 4; ++i) {
      char c = text_[pos_ + i];
      value <<= 4;
      if (c >= '0' && c <= '9') {
        value |= static_cast<unsigned int>(c - '0');
      } else if (c >= 'a' && c <= 'f') {
        value |= static_cast<unsigned int>(c - 'a' + 10);
      } else if (c >= 'A' && c <= 'F') {
        value |= static_cast<unsigned int>(c - 'A' + 10);
      } else {
        return false;
      }
    }
    pos_ += 4;
    return true;
  }

  bool parseString(std::string& out) {
    if (!consume('"')) return false;
    out.clear();
    while (pos_ < text_.size()) {
      unsigned char c = static_cast<unsigned char>(text_[pos_++]);
      if (c == '"') return true;
      if (c == '\\') {
        if (pos_ >= text_.size()) return false;
        char escape = text_[pos_++];
        switch (escape) {
          case '"':
            out.push_back('"');
            break;
          case '\\':
            out.push_back('\\');
            break;
          case '/':
            out.push_back('/');
            break;
          case 'b':
            out.push_back('\b');
            break;
          case 'f':
            out.push_back('\f');
            break;
          case 'n':
            out.push_back('\n');
            break;
          case 'r':
            out.push_back('\r');
            break;
          case 't':
            out.push_back('\t');
            break;
          case 'u': {
            unsigned int code = 0;
            if (!parseHex4(code)) return false;
            if (code >= 0xD800 && code <= 0xDBFF && pos_ + 2 <= text_.size() && text_[pos_] == '\\' &&
                text_[pos_ + 1] == 'u') {
              size_t saved = pos_;
              pos_ += 2;
              unsigned int low = 0;
              if (parseHex4(low) && low >= 0xDC00 && low <= 0xDFFF) {
                code = 0x10000 + ((code - 0xD800) << 10) + (low - 0xDC00);
              } else {
                pos_ = saved;
              }
            }
            appendUtf8(out, code);
            break;
          }
          default:
            return false;
        }
      } else {
        out.push_back(static_cast<char>(c));
      }
    }
    return false;
  }

  bool parseNumber(JsonValue& out) {
    size_t start = pos_;
    if (pos_ < text_.size() && text_[pos_] == '-') ++pos_;
    while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    if (pos_ < text_.size() && text_[pos_] == '.') {
      ++pos_;
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    }
    if (pos_ < text_.size() && (text_[pos_] == 'e' || text_[pos_] == 'E')) {
      ++pos_;
      if (pos_ < text_.size() && (text_[pos_] == '+' || text_[pos_] == '-')) ++pos_;
      while (pos_ < text_.size() && text_[pos_] >= '0' && text_[pos_] <= '9') ++pos_;
    }
    if (pos_ == start) return false;
    out.type = JsonValue::Type::Number;
    out.number = std::strtod(text_.substr(start, pos_ - start).c_str(), nullptr);
    return true;
  }

  bool parseValue(JsonValue& out) {
    skipWhitespace();
    if (pos_ >= text_.size()) return false;
    char c = text_[pos_];
    if (c == '"') {
      out.type = JsonValue::Type::String;
      return parseString(out.string);
    }
    if (c == '{') {
      ++pos_;
      out.type = JsonValue::Type::Object;
      out.object.clear();
      skipWhitespace();
      if (consume('}')) return true;
      while (true) {
        skipWhitespace();
        std::string key;
        if (!parseString(key)) return false;
        skipWhitespace();
        if (!consume(':')) return false;
        JsonValue value;
        if (!parseValue(value)) return false;
        out.object[key] = std::move(value);
        skipWhitespace();
        if (consume(',')) continue;
        return consume('}');
      }
    }
    if (c == '[') {
      ++pos_;
      out.type = JsonValue::Type::Array;
      out.array.clear();
      skipWhitespace();
      if (consume(']')) return true;
      while (true) {
        JsonValue value;
        if (!parseValue(value)) return false;
        out.array.push_back(std::move(value));
        skipWhitespace();
        if (consume(',')) continue;
        return consume(']');
      }
    }
    if (c == 't' && text_.compare(pos_, 4, "true") == 0) {
      pos_ += 4;
      out.type = JsonValue::Type::Bool;
      out.boolean = true;
      return true;
    }
    if (c == 'f' && text_.compare(pos_, 5, "false") == 0) {
      pos_ += 5;
      out.type = JsonValue::Type::Bool;
      out.boolean = false;
      return true;
    }
    if (c == 'n' && text_.compare(pos_, 4, "null") == 0) {
      pos_ += 4;
      out.type = JsonValue::Type::Null;
      return true;
    }
    if (c == '-' || (c >= '0' && c <= '9')) return parseNumber(out);
    return false;
  }
};

}  // namespace

bool parseJson(const std::string& text, JsonValue& out, std::string* error) {
  Parser parser(text);
  if (parser.parse(out)) return true;
  if (error != nullptr) *error = "invalid JSON";
  return false;
}

}  // namespace fs51