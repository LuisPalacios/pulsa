#include "yaml_scan.hpp"

#include <yaml-cpp/eventhandler.h>
#include <yaml-cpp/exceptions.h>
#include <yaml-cpp/parser.h>

#include <set>
#include <sstream>
#include <string>
#include <utility>
#include <vector>

namespace pulsa::detail {
namespace {

// Thrown from inside the event handler to stop the parser at the first refusal.
struct Stop {
    ConfigError error;
};

class Scanner final : public YAML::EventHandler {
public:
    explicit Scanner(std::string file) : file_(std::move(file)) {}

    int documents() const { return documents_; }

    void OnDocumentStart(const YAML::Mark& mark) override {
        ++documents_;
        if (documents_ > 1) {
            refuse(mark, "a file holds one document");
        }
    }
    void OnDocumentEnd() override {}

    void OnNull(const YAML::Mark& mark, YAML::anchor_t anchor) override {
        check_anchor(mark, anchor);
        value_or_key(mark, nullptr);
    }

    void OnAlias(const YAML::Mark& mark, YAML::anchor_t) override { refuse(mark, "aliases are not allowed"); }

    void OnScalar(const YAML::Mark& mark, const std::string& tag, YAML::anchor_t anchor,
                  const std::string& value) override {
        check_anchor(mark, anchor);
        check_tag(mark, tag);
        value_or_key(mark, &value);
    }

    void OnSequenceStart(const YAML::Mark& mark, const std::string& tag, YAML::anchor_t anchor,
                         YAML::EmitterStyle::value) override {
        open(mark, tag, anchor, false);
    }
    void OnSequenceEnd() override { close(); }

    void OnMapStart(const YAML::Mark& mark, const std::string& tag, YAML::anchor_t anchor,
                    YAML::EmitterStyle::value) override {
        open(mark, tag, anchor, true);
    }
    void OnMapEnd() override { close(); }

private:
    struct Frame {
        bool is_map = false;
        bool expecting_key = true;
        std::set<std::string> keys;
    };

    [[noreturn]] void refuse(const YAML::Mark& mark, std::string message, std::string key = {}) const {
        throw Stop{ConfigError{file_, mark.line + 1, mark.column + 1, std::move(key), std::move(message)}};
    }

    void check_anchor(const YAML::Mark& mark, YAML::anchor_t anchor) const {
        if (anchor != YAML::NullAnchor) {
            refuse(mark, "anchors are not allowed");
        }
    }

    void check_tag(const YAML::Mark& mark, const std::string& tag) const {
        // "?" marks a plain scalar or collection, "!" a quoted scalar; anything else is an explicit tag.
        if (!tag.empty() && tag != "?" && tag != "!") {
            refuse(mark, "tags are not allowed");
        }
    }

    // A map alternates keys and values. A key must be text and appear once.
    void value_or_key(const YAML::Mark& mark, const std::string* scalar) {
        if (stack_.empty() || !stack_.back().is_map) {
            return;
        }
        Frame& frame = stack_.back();
        if (frame.expecting_key) {
            if (scalar == nullptr) {
                refuse(mark, "a key must be text");
            }
            if (!frame.keys.insert(*scalar).second) {
                refuse(mark, "this key appears twice in the same map", *scalar);
            }
            frame.expecting_key = false;
        } else {
            frame.expecting_key = true;
        }
    }

    void open(const YAML::Mark& mark, const std::string& tag, YAML::anchor_t anchor, bool is_map) {
        check_anchor(mark, anchor);
        check_tag(mark, tag);
        if (!stack_.empty() && stack_.back().is_map && stack_.back().expecting_key) {
            refuse(mark, "a key must be text");
        }
        if (static_cast<int>(stack_.size()) >= kMaxDepth) {
            refuse(mark, "the file nests deeper than " + std::to_string(kMaxDepth) + " levels");
        }
        stack_.push_back(Frame{is_map, true, {}});
    }

    void close() {
        if (!stack_.empty()) {
            stack_.pop_back();
        }
        if (!stack_.empty() && stack_.back().is_map) {
            stack_.back().expecting_key = true;
        }
    }

    std::string file_;
    std::vector<Frame> stack_;
    int documents_ = 0;
};

}  // namespace

std::optional<ConfigError> scan_yaml(std::string_view text, std::string_view file_name) {
    std::istringstream input{std::string{text}};
    Scanner scanner{std::string{file_name}};
    try {
        YAML::Parser parser(input);
        while (parser.HandleNextDocument(scanner)) {
        }
    } catch (const Stop& stop) {
        return stop.error;
    } catch (const YAML::Exception& e) {
        return ConfigError{std::string{file_name}, e.mark.line + 1, e.mark.column + 1, {}, "not valid YAML: " + e.msg};
    }
    if (scanner.documents() == 0) {
        return ConfigError{std::string{file_name}, 0, 0, {}, "the file is empty"};
    }
    return std::nullopt;
}

}  // namespace pulsa::detail
