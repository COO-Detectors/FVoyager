#!/usr/bin/env python3
"""Report what changed in the plugin API between two versions.

    tools/plugin_api.py --base origin/main -p build/linux-checks

compares the headers named in tools/plugin_surface.h, with the headers of
ours that they include, and prints a Markdown report of three kinds of change:

  breaking   a plugin that uses it no longer compiles (or means something else)
  rebuild    it compiles as it is, but a plugin built before no longer works:
             sizes, offsets, virtual functions, symbols (the ABI)
  added      new, and harmless to plugins

It only reads the headers, so the base version need not be built. It takes the
compiler flags from a build's compile_commands.json, and needs libclang and its
Python bindings (Fedora: python3-clang).

The exit status is 0 whatever it finds, unless --strict: then 1 when something
is breaking. Failing to read a version's headers is always an error (2).
"""

import argparse
import json
import re
import shlex
import subprocess
import sys
import tempfile
from pathlib import Path

import clang.cindex as ci
from clang.cindex import AccessSpecifier, CursorKind

SURFACE = "tools/plugin_surface.h"
FLAGS_FROM = "plugins/plot/Plot.cpp"   # uses the plugin API, Qt and Qwt

RECORDS = (CursorKind.CLASS_DECL, CursorKind.STRUCT_DECL, CursorKind.CLASS_TEMPLATE, CursorKind.UNION_DECL)
FUNCTIONS = (CursorKind.FUNCTION_DECL, CursorKind.CXX_METHOD, CursorKind.CONSTRUCTOR,
             CursorKind.CONVERSION_FUNCTION, CursorKind.FUNCTION_TEMPLATE)
ALIASES = (CursorKind.TYPE_ALIAS_DECL, CursorKind.TYPEDEF_DECL, CursorKind.TYPE_ALIAS_TEMPLATE_DECL)

# What Q_OBJECT and the like declare; nothing a plugin calls by itself.
MOC = re.compile(r"^(qt_\w+|metaObject|staticMetaObject|tr|QPrivateSignal)$")


class Api:
    """The declarations of one version, by qualified name."""

    def __init__(self, left_out=()):
        self.left_out = set(left_out)   # names that are not for plugins
        self.headers = set()
        self.types = {}       # name -> kind
        self.bases = {}       # class -> its public and protected bases
        self.traits = {}      # class -> {"final", "abstract"}
        self.functions = {}   # name -> {signature: Function}
        self.values = {}      # variables, fields, enumerators, aliases, macros -> text
        self.sizes = {}       # class -> bytes
        self.fields = {}      # class -> {field: offset in bits}
        self.aggregates = set()   # classes that Name{a, b} fills field by field
        self.virtuals = {}    # class -> its virtual functions, in order
        self.numbers = {}     # enumerator -> value


class Function:
    def __init__(self, cursor):
        args = [c for c in cursor.get_children() if c.kind == CursorKind.PARM_DECL]
        self.params = [spelling(a.type) for a in args]
        self.required = sum(1 for a in args if not has_default(a))
        self.result = "" if cursor.kind == CursorKind.CONSTRUCTOR else spelling(cursor.result_type)
        self.static = cursor.is_static_method()
        self.const = cursor.is_const_method()
        self.pure = cursor.is_pure_virtual_method()
        self.virtual = cursor.is_virtual_method()
        self.protected = cursor.access_specifier == AccessSpecifier.PROTECTED
        self.symbol = cursor.mangled_name

    def signature(self):
        return f"({', '.join(self.params)}){' const' if self.const else ''}"

    def text(self, name):
        shown = [p + (" = …" if i >= self.required else "") for i, p in enumerate(self.params)]
        head = "protected: " if self.protected else ""
        head += "static " if self.static else ""
        head += self.result + " " if self.result else ""
        return f"{head}{name}({', '.join(shown)}){' const' if self.const else ''}"

    def still_serves(self, old):
        """Whether calls written for `old` compile with this one instead."""
        return (self.params[:len(old.params)] == old.params and self.required <= old.required
                and self.result == old.result and (self.const or not old.const)
                and (self.static or not old.static) and (old.protected or not self.protected))


def spelling(type_):
    # Clang writes a type as the header does; name ours in full, so that a
    # change of `using` or namespace is not taken for a change of type.
    return re.sub(r"\s+", " ", type_.spelling)


def has_default(param):
    return any(t.spelling == "=" for t in param.get_tokens())


def visible(cursor):
    return cursor.access_specifier not in (AccessSpecifier.PRIVATE,)


def qualified(cursor):
    parts = []
    while cursor is not None and cursor.kind != CursorKind.TRANSLATION_UNIT:
        if cursor.spelling and not (cursor.kind == CursorKind.NAMESPACE and "(" in cursor.spelling):
            parts.append(cursor.spelling)
        cursor = cursor.semantic_parent
    return "::".join(reversed(parts))


def flags(build):
    """The compiler flags of a plugin, and the source folder they are for."""
    for entry in json.loads((build / "compile_commands.json").read_text()):
        file = Path(entry["directory"], entry["file"])
        if file.as_posix().endswith("/" + FLAGS_FROM):
            args = entry.get("arguments") or shlex.split(entry["command"])
            kept, i = [], 1
            while i < len(args):
                if args[i] in ("-I", "-isystem", "-D"):
                    kept += args[i:i + 2]
                    i += 1
                elif args[i].startswith(("-I", "-D", "-std=")):
                    kept.append(args[i])
                i += 1
            return kept, file.as_posix()[:-len("/" + FLAGS_FROM)]
    sys.exit(f"{build}/compile_commands.json has no {FLAGS_FROM}")


def system_includes():
    """Clang's own headers and GCC's, which libclang may not find by itself."""
    own = sorted(Path("/usr").glob("lib*/clang/*/include/stddef.h"))
    out = subprocess.run(["c++", "-E", "-x", "c++", "-v", "/dev/null"], check=True, capture_output=True,
                         text=True).stderr
    block = re.search(r"#include <\.\.\.> search starts here:\n(.*?)End of search list", out, re.S)
    found = [Path(line.strip()).resolve() for line in block.group(1).splitlines()] if block else []
    # Without GCC's private headers (stddef.h, intrinsics): Clang has its own.
    return [*(["-resource-dir", str(own[-1].parent.parent)] if own else []),
            *(a for p in found if not re.search(r"/lib(64)?/gcc/.*/include(-fixed)?$", str(p))
              for a in ("-isystem", str(p)))]


def read(tree, surface, args, source, build):
    """Read the API of the version in the folder `tree`."""
    def move(a):   # the flags name the folder that was built
        m = re.match(r"(-I|-isystem)?(.*)", a)
        path = m.group(2)
        if path.startswith(source + "/") and not path.startswith(str(build) + "/") and "/build/" not in path:
            path = str(tree) + path[len(source):]
        return (m.group(1) or "") + path

    # A header that this version does not have is skipped, and what it
    # declared is then reported as removed or added.
    listed = surface.read_text()
    text = re.sub(r'#include ("[^"]+")', r"#if __has_include(\1)\n#include \1\n#endif", listed)
    unit = ci.Index.create().parse(
        str(tree / "plugin_surface.cpp"), args=["-xc++", *map(move, args), *system_includes()],
        unsaved_files=[(str(tree / "plugin_surface.cpp"), text)],
        options=ci.TranslationUnit.PARSE_DETAILED_PROCESSING_RECORD | ci.TranslationUnit.PARSE_SKIP_FUNCTION_BODIES)
    errors = [d for d in unit.diagnostics if d.severity >= ci.Diagnostic.Error]
    if errors:
        print(f"Cannot read the headers in {tree}:", *map(str, errors[:10]), sep="\n  ", file=sys.stderr)
        sys.exit(2)

    api = Api(re.findall(r"not for plugins: (\S+)", listed))
    root = str(tree / "src") + "/"

    def ours(cursor):
        file = cursor.location.file
        return file is not None and file.name.startswith(root)

    for cursor in unit.cursor.get_children():
        if ours(cursor):
            api.headers.add(cursor.location.file.name.split("/include/", 1)[-1])
            visit(api, cursor)
    return api


def visit(api, c):
    if c.kind == CursorKind.NAMESPACE:
        if c.spelling != "detail":
            for child in c.get_children():
                visit(api, child)
        return
    if c.kind == CursorKind.LINKAGE_SPEC or c.kind == CursorKind.UNEXPOSED_DECL:
        for child in c.get_children():
            visit(api, child)
        return
    if not visible(c) or MOC.match(c.spelling) or c.is_deleted_method():
        return
    name = qualified(c)
    if name in api.left_out:
        return
    if c.kind == CursorKind.MACRO_DEFINITION:
        if c.spelling.startswith("FV_"):
            api.values[c.spelling] = "macro " + " ".join(t.spelling for t in c.get_tokens())
    elif c.kind in RECORDS:
        if c.is_definition():
            record(api, name, c)
    elif c.kind == CursorKind.ENUM_DECL and c.is_definition():
        api.types[name] = "enum"
        for e in c.get_children():
            if e.kind == CursorKind.ENUM_CONSTANT_DECL:
                api.values[f"{name}::{e.spelling}"] = "enumerator"
                api.numbers[f"{name}::{e.spelling}"] = e.enum_value
    elif c.kind in FUNCTIONS:
        f = Function(c)
        api.functions.setdefault(name, {})[f.signature()] = f
    elif c.kind in ALIASES:
        api.values[name] = "alias of " + (spelling(c.underlying_typedef_type)
                                          if c.kind != CursorKind.TYPE_ALIAS_TEMPLATE_DECL else "a template")
    elif c.kind in (CursorKind.VAR_DECL, CursorKind.FIELD_DECL):
        api.values[name] = spelling(c.type)


def record(api, name, c):
    api.types[name] = "class"
    api.bases[name] = [spelling(b.type) for b in c.get_children()
                       if b.kind == CursorKind.CXX_BASE_SPECIFIER and visible(b)]
    api.traits[name] = {t for t, on in (
        ("final", any(k.kind == CursorKind.CXX_FINAL_ATTR for k in c.get_children())),
        ("abstract", c.is_abstract_record())) if on}
    if c.kind != CursorKind.CLASS_TEMPLATE:
        api.sizes[name] = c.type.get_size()
        api.fields[name] = {k.spelling: k.get_field_offsetof() for k in c.get_children()
                            if k.kind == CursorKind.FIELD_DECL and visible(k)}
        if not any(k.kind == CursorKind.CONSTRUCTOR or (k.kind == CursorKind.FIELD_DECL and
                   k.access_specifier != AccessSpecifier.PUBLIC) for k in c.get_children()):
            api.aggregates.add(name)
        api.virtuals[name] = [k.spelling + Function(k).signature() for k in c.get_children()
                              if k.kind in (CursorKind.CXX_METHOD, CursorKind.DESTRUCTOR) and k.is_virtual_method()]
    for child in c.get_children():
        visit(api, child)


def parent(name):
    return name.rpartition("::")[0]


def compare(old, new):
    breaking, rebuild, added = [], [], []
    gone = {t for t in old.types if t not in new.types}

    def inside(name, names):
        while name := parent(name):
            if name in names:
                return True
        return False

    for name in sorted(gone):
        if not inside(name, gone):
            breaking.append(f"`{name}`: removed")
    for name in sorted(old.types.keys() & new.types.keys()):
        for base in old.bases.get(name, []):
            if base not in new.bases.get(name, []):
                breaking.append(f"`{name}`: no longer derives from `{base}`")
        before, after = list(old.fields.get(name, [])), list(new.fields.get(name, []))
        if name in old.aggregates and set(before) <= set(after) and after[:len(before)] != before:
            short = name.rpartition("::")[2]
            breaking.append(f"`{name}`: a field was put before others, which changes what `{short}{{a, b}}` fills")
        for trait in sorted(new.traits.get(name, set()) - old.traits.get(name, set())):
            breaking.append(f"`{name}`: is now {trait}")

    for name, text in sorted(old.values.items()):
        if inside(name, gone):
            continue
        now = new.values.get(name)
        if now is None:
            breaking.append(f"`{name}`: removed")
        elif now != text:
            breaking.append(f"`{name}`: was `{text}`, now `{now}`")

    for name, overloads in sorted(old.functions.items()):
        if inside(name, gone):
            continue
        now = new.functions.get(name, {})
        if not now:
            breaking.append(f"`{name}()`: removed")
            continue
        for signature, f in overloads.items():
            same = now.get(signature)
            if f.virtual and same is None:
                breaking.append(f"`{f.text(name)}`: virtual function changed, overriding it no longer works")
            elif not any(g.still_serves(f) for g in ([same] if same else now.values())):
                rest = [same] if same else [g for s, g in now.items() if s not in overloads]
                breaking.append(f"`{f.text(name)}`: " + (
                    "now " + " or ".join(f"`{g.text(name)}`" for g in rest) if rest else "this overload was removed"))
            elif same is None:
                more = any(len(g.params) > len(f.params) and g.still_serves(f) for g in now.values())
                rebuild.append(f"`{name}()`: " + ("parameters added" if more else "is now const"))
            elif same.symbol != f.symbol:
                rebuild.append(f"`{name}()`: symbol changed")
    for name, overloads in sorted(new.functions.items()):
        for signature, g in overloads.items():
            before = old.functions.get(name, {}).get(signature)
            if g.pure and parent(name) in old.types and not (before and before.pure):
                breaking.append(f"`{g.text(name)}`: a plugin's class must now define it")

    for name in sorted(old.sizes.keys() & new.sizes.keys()):
        if old.sizes[name] != new.sizes[name]:
            rebuild.append(f"`{name}`: size was {old.sizes[name]} bytes, now {new.sizes[name]}")
        elif any(new.fields[name].get(f, at) != at for f, at in old.fields[name].items()):
            rebuild.append(f"`{name}`: fields moved")
        if old.virtuals[name] != new.virtuals[name]:
            rebuild.append(f"`{name}`: virtual functions changed")
    for name, value in sorted(old.numbers.items()):
        if new.numbers.get(name, value) != value:
            rebuild.append(f"`{name}`: value was {value}, now {new.numbers[name]}")

    fresh = {t for t in new.types if t not in old.types}
    for name in sorted(fresh | (new.values.keys() - old.values.keys())):
        if not inside(name, fresh):
            added.append(f"`{name}`")
    for name, overloads in sorted(new.functions.items()):
        if not inside(name, fresh):
            before = old.functions.get(name, {})
            added += [f"`{g.text(name)}`" for s, g in overloads.items()
                      if s not in before and not any(g.still_serves(f) for f in before.values())]
    return [list(dict.fromkeys(x)) for x in (breaking, rebuild, added)]


def section(title, items, limit=60):
    if not items:
        return []
    more = [f"- … and {len(items) - limit} more"] if len(items) > limit else []
    return [f"**{title}** ({len(items)})", "", *(f"- {i}" for i in items[:limit]), *more, ""]


def git(*args):
    return subprocess.run(["git", *args], check=True, capture_output=True, text=True).stdout.strip()


def main():
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--base", required=True, help="git revision of the older version")
    parser.add_argument("--head", help="git revision of the newer one (default: the files here)")
    parser.add_argument("-p", "--build", type=Path, required=True, help="build folder with compile_commands.json")
    parser.add_argument("--libclang", help="libclang library, when the bindings do not find it")
    parser.add_argument("--strict", action="store_true", help="exit with status 1 if something is breaking")
    options = parser.parse_args()
    if options.libclang:
        ci.Config.set_library_file(options.libclang)

    here = Path(git("rev-parse", "--show-toplevel"))
    args, source = flags(options.build)
    build = options.build.resolve()
    with tempfile.TemporaryDirectory() as folder:
        def tree(revision, name):
            path = Path(folder, name).resolve()
            path.mkdir()
            archive = subprocess.run(["git", "-C", here, "archive", revision, "src"], check=True, capture_output=True)
            subprocess.run(["tar", "x", "-C", path], input=archive.stdout, check=True)
            return path

        # One list for both versions, so that only the headers' contents count.
        surface = here / SURFACE
        old = read(tree(options.base, "old"), surface, args, source, build)
        new = read(tree(options.head, "new") if options.head else here, surface, args, source, build)

    breaking, rebuild, added = compare(old, new)
    print("\n".join([
        "### Plugin API", "",
        f"{len(new.headers)} headers compared with `{options.base}`"
        + ("." if breaking or rebuild or added else ": no change."), "",
        *section("Breaking: plugins that use these need changes", breaking),
        *section("Binary only: plugins need rebuilding", rebuild),
        *section("Added", added)]))
    return 1 if options.strict and breaking else 0


if __name__ == "__main__":
    sys.exit(main())
