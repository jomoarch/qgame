#include "common/json.hpp"

#include <cerrno>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <utility>

namespace json {

// ---------------------------------------------------------------- Value 构造

Value::Value() : type_(Type::Null) {}
Value::Value(std::nullptr_t) : type_(Type::Null) {}
Value::Value(bool b) : type_(Type::Bool), bool_(b) {}
Value::Value(int v) : type_(Type::Number), number_(static_cast<double>(v)) {}
Value::Value(long long v)
    : type_(Type::Number), number_(static_cast<double>(v)) {}
Value::Value(double v) : type_(Type::Number), number_(v) {}
Value::Value(const char *s) : type_(Type::String), string_(s ? s : "") {}
Value::Value(std::string s) : type_(Type::String), string_(std::move(s)) {}
Value::Value(std::string_view s) : type_(Type::String), string_(s) {}

Value Value::array() {
  Value v;
  v.type_ = Type::Array;
  return v;
}

Value Value::object() {
  Value v;
  v.type_ = Type::Object;
  return v;
}

// ---------------------------------------------------------------- 访问

bool Value::as_bool(bool fallback) const {
  return type_ == Type::Bool ? bool_ : fallback;
}

long long Value::as_int(long long fallback) const {
  return type_ == Type::Number ? static_cast<long long>(number_) : fallback;
}

double Value::as_double(double fallback) const {
  return type_ == Type::Number ? number_ : fallback;
}

const std::string &Value::as_string() const {
  static const std::string kEmpty;
  return type_ == Type::String ? string_ : kEmpty;
}

const Value::Array &Value::items() const {
  static const Array kEmpty;
  return type_ == Type::Array ? array_ : kEmpty;
}

Value::Array &Value::items() {
  if (type_ != Type::Array) {
    type_ = Type::Array;
    array_.clear();
  }
  return array_;
}

const Value::Object &Value::members() const {
  static const Object kEmpty;
  return type_ == Type::Object ? object_ : kEmpty;
}

Value::Object &Value::members() {
  if (type_ != Type::Object) {
    type_ = Type::Object;
    object_.clear();
  }
  return object_;
}

std::size_t Value::size() const {
  switch (type_) {
  case Type::Array:
    return array_.size();
  case Type::Object:
    return object_.size();
  case Type::String:
    return string_.size();
  default:
    return 0;
  }
}

bool Value::has(std::string_view key) const {
  return type_ == Type::Object && object_.find(key) != object_.end();
}

Value &Value::operator[](std::string_view key) {
  if (type_ != Type::Object) {
    type_ = Type::Object;
    object_.clear();
  }
  return object_[std::string(key)];
}

const Value &Value::at(std::string_view key) const {
  static const Value kNull;
  if (type_ != Type::Object)
    return kNull;
  const auto it = object_.find(key);
  return it == object_.end() ? kNull : it->second;
}

const Value &Value::at(std::size_t index) const {
  static const Value kNull;
  if (type_ != Type::Array || index >= array_.size())
    return kNull;
  return array_[index];
}

void Value::push(Value item) {
  if (type_ != Type::Array) {
    type_ = Type::Array;
    array_.clear();
  }
  array_.push_back(std::move(item));
}

// ---------------------------------------------------------------- 序列化

namespace {

void append_escaped(std::string &out, std::string_view s) {
  out += '"';
  for (const unsigned char c : s) {
    switch (c) {
    case '"':
      out += "\\\"";
      break;
    case '\\':
      out += "\\\\";
      break;
    case '\b':
      out += "\\b";
      break;
    case '\f':
      out += "\\f";
      break;
    case '\n':
      out += "\\n";
      break;
    case '\r':
      out += "\\r";
      break;
    case '\t':
      out += "\\t";
      break;
    default:
      if (c < 0x20) {
        char buf[8];
        std::snprintf(buf, sizeof(buf), "\\u%04x", c);
        out += buf;
      } else {
        out += static_cast<char>(c); // 非 ASCII 按原 UTF-8 字节输出
      }
    }
  }
  out += '"';
}

} // namespace

void Value::dump_to(std::string &out) const {
  switch (type_) {
  case Type::Null:
    out += "null";
    break;
  case Type::Bool:
    out += bool_ ? "true" : "false";
    break;
  case Type::Number: {
    const double v = number_;
    if (std::isfinite(v) && v == std::floor(v) && std::fabs(v) < 1e15) {
      out += std::to_string(static_cast<long long>(v));
    } else if (std::isfinite(v)) {
      char buf[40];
      std::snprintf(buf, sizeof(buf), "%.17g", v);
      out += buf;
    } else {
      out += "null"; // NaN / Inf 不是合法 JSON
    }
    break;
  }
  case Type::String:
    append_escaped(out, string_);
    break;
  case Type::Array: {
    out += '[';
    for (std::size_t i = 0; i < array_.size(); ++i) {
      if (i)
        out += ',';
      array_[i].dump_to(out);
    }
    out += ']';
    break;
  }
  case Type::Object: {
    out += '{';
    bool first = true;
    for (const auto &kv : object_) {
      if (!first)
        out += ',';
      first = false;
      append_escaped(out, kv.first);
      out += ':';
      kv.second.dump_to(out);
    }
    out += '}';
    break;
  }
  }
}

std::string Value::dump() const {
  std::string out;
  dump_to(out);
  return out;
}

// ---------------------------------------------------------------- 解析

namespace {

void skip_ws(std::string_view s, std::size_t &i) {
  while (i < s.size()) {
    const char c = s[i];
    if (c == ' ' || c == '\t' || c == '\n' || c == '\r')
      ++i;
    else
      break;
  }
}

void append_utf8(std::string &out, unsigned cp) {
  if (cp <= 0x7F) {
    out += static_cast<char>(cp);
  } else if (cp <= 0x7FF) {
    out += static_cast<char>(0xC0 | (cp >> 6));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else if (cp <= 0xFFFF) {
    out += static_cast<char>(0xE0 | (cp >> 12));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  } else {
    out += static_cast<char>(0xF0 | (cp >> 18));
    out += static_cast<char>(0x80 | ((cp >> 12) & 0x3F));
    out += static_cast<char>(0x80 | ((cp >> 6) & 0x3F));
    out += static_cast<char>(0x80 | (cp & 0x3F));
  }
}

int hex_val(char c) {
  if (c >= '0' && c <= '9')
    return c - '0';
  if (c >= 'a' && c <= 'f')
    return c - 'a' + 10;
  if (c >= 'A' && c <= 'F')
    return c - 'A' + 10;
  return -1;
}

struct Parser {
  std::string_view s;
  std::size_t i = 0;
  std::string err;

  bool fail(const std::string &msg) {
    if (err.empty())
      err = msg + "（位置 " + std::to_string(i) + "）";
    return false;
  }

  bool parse_hex4(unsigned &out) {
    if (i + 4 > s.size())
      return fail("\\u 转义不完整");
    unsigned v = 0;
    for (int k = 0; k < 4; ++k) {
      const int h = hex_val(s[i + static_cast<std::size_t>(k)]);
      if (h < 0)
        return fail("\\u 转义含非十六进制字符");
      v = (v << 4) | static_cast<unsigned>(h);
    }
    i += 4;
    out = v;
    return true;
  }

  bool parse_string(std::string &out) {
    ++i; // 跳过开头的 '"'
    out.clear();
    while (i < s.size()) {
      const unsigned char c = static_cast<unsigned char>(s[i]);
      if (c == '"') {
        ++i;
        return true;
      }
      if (c == '\\') {
        ++i;
        if (i >= s.size())
          return fail("转义不完整");
        const char e = s[i++];
        switch (e) {
        case '"':
          out += '"';
          break;
        case '\\':
          out += '\\';
          break;
        case '/':
          out += '/';
          break;
        case 'b':
          out += '\b';
          break;
        case 'f':
          out += '\f';
          break;
        case 'n':
          out += '\n';
          break;
        case 'r':
          out += '\r';
          break;
        case 't':
          out += '\t';
          break;
        case 'u': {
          unsigned cp = 0;
          if (!parse_hex4(cp))
            return false;
          // 代理对：高位 + 紧随的 \u 低位
          if (cp >= 0xD800 && cp <= 0xDBFF && i + 1 < s.size() &&
              s[i] == '\\' && s[i + 1] == 'u') {
            const std::size_t save = i;
            i += 2;
            unsigned lo = 0;
            if (!parse_hex4(lo))
              return false;
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
              cp = 0x10000u + ((cp - 0xD800u) << 10) + (lo - 0xDC00u);
            } else {
              i = save;
            }
          }
          append_utf8(out, cp);
          break;
        }
        default:
          return fail("未知转义字符");
        }
      } else if (c < 0x20) {
        return fail("字符串含未转义控制字符");
      } else {
        out += static_cast<char>(c);
        ++i;
      }
    }
    return fail("字符串未结束");
  }

  bool parse_number(Value &out) {
    const std::size_t start = i;
    if (i < s.size() && s[i] == '-')
      ++i;
    if (i >= s.size() || s[i] < '0' || s[i] > '9')
      return fail("无效数字");
    while (i < s.size() && s[i] >= '0' && s[i] <= '9')
      ++i;
    if (i < s.size() && s[i] == '.') {
      ++i;
      if (i >= s.size() || s[i] < '0' || s[i] > '9')
        return fail("无效数字");
      while (i < s.size() && s[i] >= '0' && s[i] <= '9')
        ++i;
    }
    if (i < s.size() && (s[i] == 'e' || s[i] == 'E')) {
      ++i;
      if (i < s.size() && (s[i] == '+' || s[i] == '-'))
        ++i;
      if (i >= s.size() || s[i] < '0' || s[i] > '9')
        return fail("无效数字");
      while (i < s.size() && s[i] >= '0' && s[i] <= '9')
        ++i;
    }
    const std::string token(s.substr(start, i - start));
    errno = 0;
    char *end = nullptr;
    const double v = std::strtod(token.c_str(), &end);
    if (end != token.c_str() + token.size() || !std::isfinite(v))
      return fail("数字越界");
    out = Value(v);
    return true;
  }

  bool parse_array(Value &out, int depth) {
    if (depth > 32)
      return fail("嵌套过深");
    ++i; // '['
    out = Value::array();
    skip_ws(s, i);
    if (i < s.size() && s[i] == ']') {
      ++i;
      return true;
    }
    for (;;) {
      Value item;
      if (!parse_value(item, depth + 1))
        return false;
      out.push(std::move(item));
      skip_ws(s, i);
      if (i >= s.size())
        return fail("数组未结束");
      if (s[i] == ',') {
        ++i;
        continue;
      }
      if (s[i] == ']') {
        ++i;
        return true;
      }
      return fail("数组分隔符错误");
    }
  }

  bool parse_object(Value &out, int depth) {
    if (depth > 32)
      return fail("嵌套过深");
    ++i; // '{'
    out = Value::object();
    skip_ws(s, i);
    if (i < s.size() && s[i] == '}') {
      ++i;
      return true;
    }
    for (;;) {
      skip_ws(s, i);
      if (i >= s.size() || s[i] != '"')
        return fail("对象键必须是字符串");
      std::string key;
      if (!parse_string(key))
        return false;
      skip_ws(s, i);
      if (i >= s.size() || s[i] != ':')
        return fail("对象缺少 ':'");
      ++i;
      Value val;
      if (!parse_value(val, depth + 1))
        return false;
      out[key] = std::move(val);
      skip_ws(s, i);
      if (i >= s.size())
        return fail("对象未结束");
      if (s[i] == ',') {
        ++i;
        continue;
      }
      if (s[i] == '}') {
        ++i;
        return true;
      }
      return fail("对象分隔符错误");
    }
  }

  bool parse_value(Value &out, int depth) {
    if (depth > 32)
      return fail("嵌套过深");
    skip_ws(s, i);
    if (i >= s.size())
      return fail("意外结束");
    const char c = s[i];
    if (c == '{')
      return parse_object(out, depth);
    if (c == '[')
      return parse_array(out, depth);
    if (c == '"') {
      std::string str;
      if (!parse_string(str))
        return false;
      out = Value(std::move(str));
      return true;
    }
    if (c == 't') {
      if (s.substr(i, 4) == "true") {
        i += 4;
        out = Value(true);
        return true;
      }
      return fail("无效字面量");
    }
    if (c == 'f') {
      if (s.substr(i, 5) == "false") {
        i += 5;
        out = Value(false);
        return true;
      }
      return fail("无效字面量");
    }
    if (c == 'n') {
      if (s.substr(i, 4) == "null") {
        i += 4;
        out = Value();
        return true;
      }
      return fail("无效字面量");
    }
    if (c == '-' || (c >= '0' && c <= '9'))
      return parse_number(out);
    return fail("无效字符");
  }
};

} // namespace

bool Value::parse(std::string_view text, Value &out, std::string *error) {
  Parser p{text, 0, {}};
  Value v;
  if (!p.parse_value(v, 0)) {
    if (error)
      *error = p.err;
    return false;
  }
  skip_ws(text, p.i);
  if (p.i != text.size()) {
    if (error)
      *error = "JSON 末尾有多余内容";
    return false;
  }
  out = std::move(v);
  return true;
}

} // namespace json
