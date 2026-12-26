#pragma once
// 轻量 JSON（对象 / 数组 / 字符串 / 数字 / 布尔 /
// null），仅用于本项目内部消息与快照。 不自带格式化输出（dump
// 为紧凑格式），足够协议与日志使用。
#include <cstddef>
#include <map>
#include <string>
#include <string_view>
#include <vector>

namespace json {

class Value {
public:
  enum class Type { Null, Bool, Number, String, Array, Object };
  using Array = std::vector<Value>;
  using Object = std::map<std::string, Value, std::less<>>;

  Value();
  Value(std::nullptr_t);
  Value(bool b);
  Value(int v);
  Value(long long v);
  Value(double v);
  Value(const char *s);
  Value(std::string s);
  Value(std::string_view s);

  static Value array();
  static Value object();

  Type type() const { return type_; }
  bool is_null() const { return type_ == Type::Null; }
  bool is_bool() const { return type_ == Type::Bool; }
  bool is_number() const { return type_ == Type::Number; }
  bool is_string() const { return type_ == Type::String; }
  bool is_array() const { return type_ == Type::Array; }
  bool is_object() const { return type_ == Type::Object; }

  bool as_bool(bool fallback = false) const;
  long long as_int(long long fallback = 0) const;
  double as_double(double fallback = 0.0) const;
  const std::string &as_string() const; // 类型不符返回空串

  // 数组访问（类型不符时：const 返回空数组，非 const 会切成空数组）
  const Array &items() const;
  Array &items();
  const Object &members() const;
  Object &members();
  std::size_t size() const;

  // 对象访问
  bool has(std::string_view key) const;
  Value &operator[](std::string_view key);     // 非对象会切成空对象
  const Value &at(std::string_view key) const; // 缺失/类型不符返回静态 null
  const Value &at(std::size_t index) const;    // 越界返回静态 null

  void push(Value item); // 非数组会切成空数组

  std::string dump() const;
  static bool parse(std::string_view text, Value &out,
                    std::string *error = nullptr);

private:
  Type type_ = Type::Null;
  bool bool_ = false;
  double number_ = 0.0;
  std::string string_;
  Array array_;
  Object object_;

  void dump_to(std::string &out) const;
};

} // namespace json
