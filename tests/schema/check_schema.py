#!/usr/bin/env python3
# /// script
# requires-python = ">=3.11"
# dependencies = [
#     "jsonschema==4.25.1",
#     "ruamel.yaml==0.18.15",
# ]
# ///
"""Check the JSON Schema of the configuration against the loader's own fixtures.

The fixtures in tests/data/valid and tests/data/invalid are the ones the C++ test
test_config.cpp loads; a name that starts with "remote-" is a remote file. Every
valid fixture must pass the schema of its origin, and every invalid one must fail
it, except those named "loader-only-": they break a rule a schema cannot state,
and the check makes sure the schema still accepts them, so that the list of gaps
stays true.

The remote schema is the local one without sources and on_network_change. It is
derived here, and the committed file must match; --write rewrites it. Both carry
their license, MIT, in $comment, and schema/LICENSE holds its text.

Usage:
    uv run tests/schema/check_schema.py           # silent when everything agrees
    uv run tests/schema/check_schema.py --write   # rewrite pulsa-v1-remote.schema.json
"""

import copy
import json
import sys
from pathlib import Path

from jsonschema import Draft202012Validator
from ruamel.yaml import YAML

ROOT = Path(__file__).resolve().parents[2]
SCHEMA_DIR = ROOT / "schema"
LOCAL = SCHEMA_DIR / "pulsa-v1.schema.json"
REMOTE = SCHEMA_DIR / "pulsa-v1-remote.schema.json"
DATA = ROOT / "tests" / "data"


def derive_remote(local: dict) -> dict:
    remote = copy.deepcopy(local)
    remote["$id"] = local["$id"].replace("pulsa-v1.schema.json", "pulsa-v1-remote.schema.json")
    remote["title"] = "Pulsa configuration, version 1, remote file"
    remote["description"] = (
        "A file a source points at, such as one a server offers to its users. It holds sites and "
        "defaults, and cannot name sources or make a site knock on a network change. "
        + local["description"].split(". ", 2)[2]
    )
    del remote["properties"]["sources"]
    for name in ("defaults", "site"):
        del remote["$defs"][name]["properties"]["on_network_change"]
    del remote["$defs"]["on_network_change"]
    del remote["$defs"]["source"]
    return remote


def render(schema: dict) -> str:
    return json.dumps(schema, indent=2, ensure_ascii=False) + "\n"


def main() -> int:
    local = json.loads(LOCAL.read_text(encoding="utf-8"))
    remote = derive_remote(local)
    if "--write" in sys.argv[1:]:
        REMOTE.write_text(render(remote), encoding="utf-8", newline="\n")
        return 0

    problems = []
    if not local.get("$comment", "").startswith("SPDX-License-Identifier: MIT."):
        problems.append(f"{LOCAL.name}: $comment must start with its license, SPDX-License-Identifier: MIT.")
    if not (SCHEMA_DIR / "LICENSE").is_file():
        problems.append("schema/LICENSE is missing")
    if json.loads(REMOTE.read_text(encoding="utf-8")) != remote:
        problems.append(f"{REMOTE.name}: out of step with {LOCAL.name}; run with --write")
    for schema in (local, remote):
        Draft202012Validator.check_schema(schema)
    validators = {"local": Draft202012Validator(local), "remote": Draft202012Validator(remote)}

    yaml = YAML(typ="safe", pure=True)
    fixtures = sorted(DATA.glob("valid/*.yaml")) + sorted(DATA.glob("invalid/*.yaml"))
    if len(fixtures) < 4:
        problems.append(f"only {len(fixtures)} fixtures found under {DATA}")
    for path in fixtures:
        origin = "remote" if path.name.startswith("remote-") else "local"
        expected_valid = path.parent.name == "valid" or path.name.startswith("loader-only-")
        data = yaml.load(path.read_text(encoding="utf-8"))
        errors = list(validators[origin].iter_errors(data))
        label = f"{path.parent.name}/{path.name} ({origin} schema)"
        if expected_valid and errors:
            first = errors[0]
            where = "/".join(str(p) for p in first.absolute_path) or "(root)"
            problems.append(f"{label}: refused at {where}: {first.message}")
        if not expected_valid and not errors:
            problems.append(f"{label}: accepted, and the loader refuses it")
        if origin == "remote" and expected_valid and path.parent.name == "valid":
            if list(validators["local"].iter_errors(data)):
                problems.append(f"{label}: a valid remote file must also be a valid local file")

    for problem in problems:
        print(problem)
    return 1 if problems else 0


if __name__ == "__main__":
    sys.exit(main())
