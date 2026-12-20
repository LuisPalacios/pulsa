// Checks what the loader of design section 4.3 needs from yaml-cpp, on synthetic input only.
#include <yaml-cpp/eventhandler.h>
#include <yaml-cpp/parser.h>
#include <yaml-cpp/yaml.h>

#include <cstdio>
#include <sstream>
#include <string>

namespace {

int failures = 0;

void check(bool ok, const char* what) {
    std::printf("%s  %s\n", ok ? "PASS" : "FAIL", what);
    if (!ok) {
        ++failures;
    }
}

// Counts what the plain subset forbids: anchors, aliases, explicit tags and extra documents.
class Subset : public YAML::EventHandler {
public:
    int documents = 0;
    int anchors = 0;
    int aliases = 0;
    int tags = 0;

    void OnDocumentStart(const YAML::Mark&) override { ++documents; }
    void OnDocumentEnd() override {}
    void OnNull(const YAML::Mark&, YAML::anchor_t anchor) override { note(anchor, "?"); }
    void OnAlias(const YAML::Mark&, YAML::anchor_t) override { ++aliases; }
    void OnScalar(const YAML::Mark&, const std::string& tag, YAML::anchor_t anchor, const std::string&) override {
        note(anchor, tag);
    }
    void OnSequenceStart(const YAML::Mark&, const std::string& tag, YAML::anchor_t anchor,
                         YAML::EmitterStyle::value) override {
        note(anchor, tag);
    }
    void OnSequenceEnd() override {}
    void OnMapStart(const YAML::Mark&, const std::string& tag, YAML::anchor_t anchor,
                    YAML::EmitterStyle::value) override {
        note(anchor, tag);
    }
    void OnMapEnd() override {}

private:
    void note(YAML::anchor_t anchor, const std::string& tag) {
        if (anchor != YAML::NullAnchor) {
            ++anchors;
        }
        if (!tag.empty() && tag != "?" && tag != "!") {
            ++tags;
        }
    }
};

Subset scan(const std::string& text) {
    std::istringstream input(text);
    YAML::Parser parser(input);
    Subset subset;
    while (parser.HandleNextDocument(subset)) {
    }
    return subset;
}

const char* const kConfig = R"(version: 1
defaults:
  delay: 200ms
  family: auto
sites:
  - name: office-ssh
    host: gateway.example.org
    open:
      - 7101/udp
      - 7202/udp
      - 7303/tcp
    probe:
      type: tcp
      port: 2222
      timeout: 2s
  - name: lab
    host: 192.0.2.10
    open:
      - 7000/tcp
)";

}  // namespace

int main() {
    YAML::Node root = YAML::Load(kConfig);
    check(root["sites"].IsSequence() && root["sites"].size() == 2, "a synthetic configuration loads with its two sites");
    check(root["sites"][0]["open"][2].Scalar() == "7303/tcp", "a step reads back as the text it was written as");
    auto host = root["sites"][1]["host"];
    check(host.Mark().line == 16 && host.Mark().column == 10, "a node knows its line and column, counted from 0");

    check(YAML::Load("enabled: no")["enabled"].Scalar() == "no", "a word such as no stays text when read as a scalar");

    try {
        YAML::Load("name: a\nname: b\n");
        check(false, "a duplicate key is refused");
    } catch (const YAML::Exception& e) {
        std::printf("      duplicate key: line=%d column=%d message=%s\n", e.mark.line, e.mark.column, e.msg.c_str());
        check(true, "a duplicate key is refused");
    }

    std::string shallow(200, '[');
    shallow += std::string(200, ']');
    std::string deep(2000, '[');
    deep += std::string(2000, ']');
    check(YAML::Load(shallow).IsSequence(), "200 levels of nesting load");
    try {
        YAML::Load(deep);
        check(false, "2000 levels of nesting are refused, not a crash");
    } catch (const YAML::Exception& e) {
        std::printf("      deep nesting: %s\n", e.msg.c_str());
        check(true, "2000 levels of nesting are refused, not a crash");
    }

    Subset plain = scan(kConfig);
    check(plain.documents == 1 && plain.anchors == 0 && plain.aliases == 0 && plain.tags == 0,
          "the event parser sees one plain document");
    Subset fancy = scan("a: &x 1\nb: *x\nc: !!str 3\n---\nd: 4\n");
    std::printf("      forbidden input: documents=%d anchors=%d aliases=%d tags=%d\n", fancy.documents, fancy.anchors,
                fancy.aliases, fancy.tags);
    check(fancy.documents == 2 && fancy.anchors == 1 && fancy.aliases == 1 && fancy.tags == 1,
          "the event parser reports anchors, aliases, tags and a second document");

    try {
        YAML::Load("sites: [unclosed\n");
        check(false, "a broken file is refused with a place");
    } catch (const YAML::ParserException& e) {
        std::printf("      broken file: line=%d column=%d message=%s\n", e.mark.line, e.mark.column, e.msg.c_str());
        check(e.mark.line >= 0, "a broken file is refused with a place");
    }

    std::printf("\n%s\n", failures == 0 ? "yaml: all passed" : "yaml: some failed");
    return failures == 0 ? 0 : 1;
}
