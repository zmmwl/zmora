#include <cstdio>
#include <cstdlib>
#include <fstream>
#include <sstream>
#include <string>

#include "json.h"
#include "md_parser.h"
#include "test_util.h"

using namespace zmora;

namespace {

std::optional<JsonValue> load_spec() {
  std::ifstream input(test::data_dir() + "/commonmark-spec-0.31.2.json", std::ios::binary);
  if (!input) return std::nullopt;
  std::ostringstream buffer;
  buffer << input.rdbuf();
  return JsonValue::parse(buffer.str());
}

std::string html_for(std::string_view markdown, const ParseOptions& options) {
  StringLineSource source(markdown);
  return render_html(parse_markdown(source, options));
}

// Plain CommonMark: every extension off, since several of them (front matter, bare
// autolinks, [TOC], ...) give certain inputs a meaning the spec does not have.
ParseOptions commonmark_only() {
  ParseOptions options;
  options.gfm = false;
  options.front_matter = false;
  options.math = false;
  options.footnotes = false;
  options.toc = false;
  options.github_alerts = false;
  options.highlight = false;
  return options;
}

int env_int(const char* name, int fallback) {
  const char* value = std::getenv(name);
  return value ? std::atoi(value) : fallback;
}

// `claimed` names examples whose input means something else under the options in use,
// so their spec output does not apply. Everything else must match exactly.
int run_spec(const JsonValue& spec, const ParseOptions& options, const char* label, bool (*claimed)(int)) {
  const char* section_filter = std::getenv("ZMORA_SPEC_SECTION");
  const char* example_filter = std::getenv("ZMORA_SPEC_EXAMPLE");
  int shown = 0;
  int total = 0;
  int failed = 0;
  const int max_shown = env_int("ZMORA_SPEC_SHOW", 25);

  for (size_t i = 0; i < spec.size(); ++i) {
    const JsonValue& example = spec.at(i);
    const std::string section(example["section"].as_string());
    const std::string number = std::to_string(example["example"].as_int());
    if (section_filter && section.find(section_filter) == std::string::npos) continue;
    if (example_filter && number != example_filter) continue;

    ++total;
    const std::string actual = html_for(example["markdown"].as_string(), options);
    const std::string& expected = example["html"].as_string();
    if (actual == expected) continue;

    if (claimed && claimed(example["example"].as_int())) {
      --total;
      continue;
    }

    ++failed;
    ++test::check_count();
    // One line per mismatch keeps it easy to count failures per section.
    std::printf("FAIL %s #%s\n", section.c_str(), number.c_str());
    if (shown++ >= max_shown) continue;
    std::printf("--- %s / example %s ---\n%s\nexpected:\n%s\nactual:\n%s\n", section.c_str(), number.c_str(),
                example["markdown"].as_string().c_str(), expected.c_str(), actual.c_str());
  }
  std::printf("%s: %d examples, %d passed, %d failed\n", label, total, total - failed, failed);
  return failed;
}

// A leading `---` line opens YAML front matter, and GFM links addresses on their own,
// with or without angle brackets and with or without a scheme.
bool claimed_by_extension(int example) {
  return example == 96 || example == 98 || example == 608 || example == 611 || example == 612;
}

}  // namespace

// Every example of the CommonMark 0.31.2 specification, rendered and compared with
// the output the spec prescribes.
//
//   ZMORA_SPEC_SECTION=<name>   only run one section (substring match)
//   ZMORA_SPEC_EXAMPLE=<n>      only run one example
//   ZMORA_SPEC_SHOW=<n>         how many mismatches to print (default 25)
TEST_CASE(commonmark_spec_examples) {
  const std::optional<JsonValue> spec = load_spec();
  CHECK(spec.has_value());
  if (!spec || !spec->is_array()) return;
  ++test::check_count();
  if (run_spec(*spec, commonmark_only(), "commonmark spec", nullptr) != 0) ++test::failure_count();
}

// The same examples with every extension enabled: the extensions must leave plain
// CommonMark alone wherever they do not claim the input for themselves.
TEST_CASE(commonmark_spec_examples_with_extensions) {
  const std::optional<JsonValue> spec = load_spec();
  if (!spec || !spec->is_array()) return;
  ++test::check_count();
  if (run_spec(*spec, ParseOptions(), "commonmark spec with extensions", claimed_by_extension) != 0) {
    ++test::failure_count();
  }
}

// Prints the block outline and HTML for one input, for poking at it from the command
// line. The Markdown comes from ZMORA_MD, or from the file named by ZMORA_MD_FILE.
TEST_CASE(commonmark_debug_input) {
  std::string from_file;
  const char* path = std::getenv("ZMORA_MD_FILE");
  if (path) {
    std::ifstream input(path, std::ios::binary);
    std::ostringstream buffer;
    buffer << input.rdbuf();
    from_file = buffer.str();
  }
  const char* markdown = std::getenv("ZMORA_MD");
  if (!markdown && !path) return;
  if (!markdown) markdown = from_file.c_str();
  StringLineSource source(markdown);
  const Document doc = parse_markdown(source);
  std::printf("outline:\n%shtml:\n%s\n", block_outline(doc).c_str(), render_html(doc).c_str());
}
