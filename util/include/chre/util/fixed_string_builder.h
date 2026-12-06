/*
 * Copyright (C) 2024 The Android Open Source Project
 *
 * Licensed under the Apache License, Version 2.0 (the "License");
 * you may not use this file except in compliance with the License.
 * You may obtain a copy of the License at
 *
 *      http://www.apache.org/licenses/LICENSE-2.0
 *
 * Unless required by applicable law or agreed to in writing, software
 * distributed under the License is distributed on an "AS IS" BASIS,
 * WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
 * See the License for the specific language governing permissions and
 * limitations under the License.
 */

#ifndef CHRE_UTIL_FIXED_STRING_BUILDER_H_
#define CHRE_UTIL_FIXED_STRING_BUILDER_H_

#include <cstddef>
#include <cstdint>
#include <type_traits>

namespace chre {

/**
 * Helper wrapper for formatting integer values as hexadecimal in
 * FixedStringBuilder.
 */
template <typename T>
struct Hex {
  T value;
  bool uppercase;

  explicit Hex(T val, bool upper = false) : value(val), uppercase(upper) {}
};

/**
 * Creates a Hex wrapper for stream formatting.
 *
 * @param val The value to format as hex.
 * @param uppercase Whether to use uppercase hex characters (A-F).
 * @return Hex wrapper object.
 */
template <typename T>
Hex<T> hex(T val, bool uppercase = false) {
  return Hex<T>(val, uppercase);
}

/**
 * A stack-allocated fixed-capacity string builder.
 */
template <size_t kCapacity>
class FixedStringBuilder {
 public:
  static_assert(kCapacity > 0, "Capacity must be greater than 0");

  FixedStringBuilder() {
    mBuffer[0] = '\0';
  }

  /**
   * Constructs a string builder initialized with a null-terminated string.
   *
   * @param str The string to initialize with.
   */
  FixedStringBuilder(const char *str) {
    mBuffer[0] = '\0';
    append(str);
  }

  /**
   * Appends a null-terminated string to the buffer.
   *
   * @param str The string to append.
   * @return Reference to this object.
   */
  FixedStringBuilder &append(const char *str) {
    if (str == nullptr || mOverflow) {
      return *this;
    }
    while (*str != '\0' && mSize < kCapacity - 1) {
      mBuffer[mSize++] = *str++;
    }
    mBuffer[mSize] = '\0';
    if (*str != '\0') {
      mOverflow = true;
    }
    return *this;
  }

  /**
   * Appends an unsigned 64-bit integer formatted as decimal.
   *
   * @param val The integer to append.
   * @return Reference to this object.
   */
  FixedStringBuilder &appendInt(uint64_t val) {
    if (mOverflow) {
      return *this;
    }
    size_t digits = 1;
    for (uint64_t temp = val; temp >= 10; temp /= 10) {
      digits++;
    }
    if (mSize + digits >= kCapacity) {
      mOverflow = true;
      return *this;
    }
    mBuffer[mSize + digits] = '\0';
    size_t writePos = mSize + digits;
    do {
      writePos--;
      mBuffer[writePos] = static_cast<char>('0' + (val % 10));
      val /= 10;
    } while (writePos > mSize);
    mSize += digits;
    return *this;
  }

  /**
   * Appends a signed 64-bit integer formatted as decimal.
   *
   * @param val The integer to append.
   * @return Reference to this object.
   */
  FixedStringBuilder &appendInt(int64_t val) {
    if (mOverflow) {
      return *this;
    }
    if (val < 0) {
      append("-");
      uint64_t uval = static_cast<uint64_t>(0) - static_cast<uint64_t>(val);
      return appendInt(uval);
    }
    return appendInt(static_cast<uint64_t>(val));
  }

  /**
   * Appends any integral type formatted as decimal.
   */
  template <typename IntType,
            typename = std::enable_if_t<std::is_integral<IntType>::value>>
  FixedStringBuilder &appendInt(IntType val) {
    if (std::is_signed<IntType>::value) {
      return appendInt(static_cast<int64_t>(val));
    } else {
      return appendInt(static_cast<uint64_t>(val));
    }
  }

  /**
   * Appends an unsigned 64-bit integer formatted as hexadecimal.
   *
   * @param val The integer to append.
   * @param uppercase Whether to format hex digits with uppercase letters (A-F).
   * @return Reference to this object.
   */
  FixedStringBuilder &appendHex(uint64_t val, bool uppercase = false) {
    if (mOverflow) {
      return *this;
    }
    size_t digits = 1;
    for (uint64_t temp = val; temp >= 16; temp /= 16) {
      digits++;
    }
    if (mSize + digits >= kCapacity) {
      mOverflow = true;
      return *this;
    }
    mBuffer[mSize + digits] = '\0';
    size_t writePos = mSize + digits;
    const char *hexChars = uppercase ? "0123456789ABCDEF" : "0123456789abcdef";
    do {
      writePos--;
      mBuffer[writePos] = hexChars[val & 0xf];
      val >>= 4;
    } while (writePos > mSize);
    mSize += digits;
    return *this;
  }

  /**
   * Appends any integral type formatted as hexadecimal.
   */
  template <typename IntType,
            typename = std::enable_if_t<std::is_integral<IntType>::value>>
  FixedStringBuilder &appendHex(IntType val, bool uppercase = false) {
    return appendHex(
        static_cast<uint64_t>(static_cast<std::make_unsigned_t<IntType>>(val)),
        uppercase);
  }

  /**
   * Appends any enum type formatted as hexadecimal.
   */
  template <typename EnumType,
            std::enable_if_t<std::is_enum<EnumType>::value, int> = 0>
  FixedStringBuilder &appendHex(EnumType val, bool uppercase = false) {
    return appendHex(
        static_cast<typename std::underlying_type<EnumType>::type>(val),
        uppercase);
  }

  /**
   * Stream operator overload for strings.
   */
  FixedStringBuilder &operator<<(const char *str) {
    return append(str);
  }

  /**
   * Stream operator overload for integers.
   */
  template <typename IntType,
            std::enable_if_t<std::is_integral<IntType>::value, int> = 0>
  FixedStringBuilder &operator<<(IntType val) {
    return appendInt(val);
  }

  /**
   * Stream operator overload for enums.
   */
  template <typename EnumType,
            std::enable_if_t<std::is_enum<EnumType>::value, int> = 0>
  FixedStringBuilder &operator<<(EnumType val) {
    return appendInt(
        static_cast<typename std::underlying_type<EnumType>::type>(val));
  }

  /**
   * Stream operator overload for Hex wrappers.
   */
  template <typename T>
  FixedStringBuilder &operator<<(const Hex<T> &h) {
    return appendHex(h.value, h.uppercase);
  }

  /**
   * Returns a pointer to the null-terminated string.
   */
  const char *c_str() const {
    return mBuffer;
  }

  /**
   * Returns the current length of the string.
   */
  size_t size() const {
    return mSize;
  }

  /**
   * Returns true if no overflow occurred during formatting.
   */
  bool ok() const {
    return !mOverflow;
  }

  /**
   * Returns true if the string is empty.
   */
  bool empty() const {
    return mSize == 0;
  }

  /**
   * Resets the builder.
   */
  void clear() {
    mBuffer[0] = '\0';
    mSize = 0;
    mOverflow = false;
  }

 private:
  char mBuffer[kCapacity];
  size_t mSize = 0;
  bool mOverflow = false;
};

}  // namespace chre

#endif  // CHRE_UTIL_FIXED_STRING_BUILDER_H_
