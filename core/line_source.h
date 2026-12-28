#pragma once

#include <cstddef>
#include <string_view>
#include <vector>

namespace zmora {

// Read-only view of a document as lines, without their terminators.
class LineSource {
 public:
  virtual ~LineSource() = default;
  virtual size_t line_count() const = 0;
  virtual std::string_view line(size_t index) const = 0;
};

// A LineSource over text owned elsewhere, which must outlive it. Lines are split on
// '\n' and a trailing '\r' is dropped from each.
class StringLineSource : public LineSource {
 public:
  explicit StringLineSource(std::string_view text);

  size_t line_count() const override { return starts_.size(); }
  std::string_view line(size_t index) const override;

 private:
  std::string_view text_;
  std::vector<size_t> starts_;
};

}  // namespace zmora
