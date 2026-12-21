// Goose compiler - static C-emitting frontend library.
#include "includes.h"
#include "build_paths.h"
#include "utils.h"
#include "small_vector.h"
#include "flat_map.h"
#include "lexer.h"
#include "ast.h"
#include "dump.h"
#include "clone.h"
#include "parser.h"
#include "resolve.h"
#include "builtins.h"
#include "gfx.h"
#include "typecheck.h"
#include "typecheck_types.h"
#include "typecheck_exprs.h"
#include "typecheck_expansion.h"
#include "typecheck_flow.h"
#include "typecheck_linear.h"
#include "typecheck_coro.h"
#include "typecheck_calls.h"
#include "typecheck_builtins.h"
#include "typecheck_nodes.h"
#include "optimize.h"
#include "optimize_basecase.h"
#include "optimize_tre.h"
#include "optimize_loops.h"
#include "optimize_reassoc.h"
#include "bce.h"
#include "codegen.h"
#include "codegen_types.h"
#include "codegen_frames.h"
#include "codegen_values.h"
#include "codegen_construct.h"
#include "codegen_stmts.h"
#include "codegen_calls.h"
#include "codegen_builtins.h"
#include "codegen_render.h"
#include "codegen_emit.h"
#include "codegen_stacks.h"
#include "codegen_merge.h"
#include "codegen_coro.h"
#include "codegen_nodes.h"
#include "runtime_inline.h"
#include "process.h"
#include "progress.h"
#include "buildfile.h"
#include "json.h"
#include "codegen_debugmap.h"
#include "toolchain.h"
#include "builtin.h"
#include "build.h"
#include "packages.h"
#include "native.h"
#include "goose_frontend.h"

namespace goose {

string DirOf(const string &path) {
    auto pos = path.find_last_of("/\\");
    return pos == string::npos ? "" : path.substr(0, pos + 1);
}

string ExePath(const char *argv0);

static bool FileExists(const string &path) {
    auto f = fopen(path.c_str(), "rb");
    if (f) fclose(f);
    return f != nullptr;
}

// A path split on either separator, with "." and cancelled "x/.." dropped. A
// path with a leading separator keeps a leading empty component ("/a" ->
// {"", "a"}), so two rooted paths share it and a rooted and a relative one
// never do; "" and "./" are the relative {}.
static vector<string> PathParts(const string &path) {
    vector<string> parts;
    string cur;
    for (size_t i = 0; i <= path.size(); i++) {
        auto c = i < path.size() ? path[i] : '/';
        if (c != '/' && c != '\\') { cur += c; continue; }
        if (i == 0 && i < path.size()) parts.push_back(cur);
        else if (cur == "." || cur.empty()) {}
        else if (cur == ".." && !parts.empty() && parts.back() != "..") parts.pop_back();
        else parts.push_back(cur);
        cur.clear();
    }
    return parts;
}

// `path` as reached from `dir`. Returns it unchanged where no relative path
// exists or one cannot be computed by name alone: an absolute path against a
// relative directory or the other way round, two absolute paths under
// different Windows drives, or a leftover ".." that only the filesystem could
// resolve.
string RelativeTo(const string &path, const string &dir) {
    auto p = PathParts(path), d = PathParts(dir);
    if (p.empty()) return path;
    auto updir = [](const vector<string> &parts) {
        for (auto &part : parts) if (part == "..") return true;
        return false;
    };
    if (updir(p) || updir(d)) return path;
    // A leading "" (rooted) or "C:" (drive) both sit in the first component.
    auto rooted = [](const vector<string> &parts) {
        return !parts.empty() && (parts[0].empty() || parts[0].back() == ':');
    };
    if (rooted(p) != rooted(d)) return path;
    if (rooted(p) && p[0] != d[0]) return path;
    // The last component of `path` is the file itself, never a shared directory.
    size_t i = 0;
    while (i + 1 < p.size() && i < d.size() && p[i] == d[i]) i++;
    string rel;
    for (size_t up = i; up < d.size(); up++) rel += "../";
    for (; i < p.size(); i++) {
        rel += p[i];
        if (i + 1 < p.size()) rel += '/';
    }
    return rel;
}

// Where the standard library lives (§11.1): an explicit --stdlib or
// GOOSE_STDLIB, else a `stdlib/` directory found by walking up from the
// executable (a release's, or the source tree's for a build inside it), else
// the one CMake was configured with (GOOSE_STDLIB_PATH: the source tree's, or
// a package's install location). A directory more than one of those name is
// in the list once, as the first named it.
vector<string> StdlibDirs(const string &stdlibdir, const string &exe) {
    vector<string> cands;
    if (!stdlibdir.empty()) cands.push_back(cat(stdlibdir, "/"));
    if (auto env = getenv("GOOSE_STDLIB")) cands.push_back(cat(env, "/"));
    auto exedir = DirOf(exe);
    cands.push_back(cat(exedir, "stdlib/"));
    cands.push_back(cat(exedir, "../stdlib/"));
    cands.push_back(cat(exedir, "../../stdlib/"));
    cands.push_back(cat(exedir, "../../../stdlib/"));
    #ifdef GOOSE_STDLIB_PATH
        if (*GOOSE_STDLIB_PATH) cands.push_back(cat(GOOSE_STDLIB_PATH, "/"));
    #endif
    cands.push_back("stdlib/");
    vector<string> dirs;
    set<string> seen;
    for (auto &dir : cands) {
        std::error_code ec;
        auto canon = filesystem::weakly_canonical(filesystem::path(dir), ec);
        // Normalized: its files' paths are what diagnostics and runtime errors print.
        if (seen.insert(ec ? dir : canon.string()).second)
            dirs.push_back(filesystem::path(dir).lexically_normal().generic_string());
    }
    return dirs;
}

// A package the root file declared with `import name from "source";`
// (docs/design/packages.md §4.3).
struct DeclaredPackage {
    PackageSource source;
    int pkg = 0;             // Its index in Ast::packages.
    int line = 0;            // Where the root declared it.
};

// An error at an import in the file named `file`: over the whole `import ...;`.
static Diagnostic ImportDiagnostic(const string &file, const Import &imp, const string &msg) {
    Diagnostic d;
    d.where = LocOf(imp.line);
    if (imp.end.line > 0) {
        d.where.endline = imp.end.line;
        d.where.endcol = imp.end.col;
    }
    d.message = msg;
    d.text = RenderDiagnostic(d, file, {});
    return d;
}

[[noreturn]] static void ImportError(const string &file, const Import &imp, const string &msg) {
    auto d = ImportDiagnostic(file, imp, msg);
    throw CompileError { d.text, { d } };
}

// Parses a root file and, transitively, everything it imports (each file once).
// `import a.b;` resolves relative to the importing file's package root (§11.1):
// the root file's directory for the program's own files, a library's
// directory for its modules; then as a module of a package the root
// declared; then in the standard library. `import .a.b;` resolves relative to
// the importing file's directory. `import name from "source";` declares a
// package in the root file and is a requirement anywhere else, which the
// root's declaration must satisfy (docs/design/packages.md §4.3). A file's
// text comes from `sources` where that has it (SourceProvider, utils.h),
// else from disk. `exedir` is the compiler's directory, where a release
// keeps the packages compiled into it. An import that fails is reported
// at the import (Ast::Report), and the program goes on without what it
// would have loaded: the names it would have declared are unknown where
// they are used.
void ParseProgram(Ast &ast, const string &rootpath, const vector<string> &stdlibdirs,
                  const string &exedir, const SourceProvider &sources = {}) {
    auto available = [&](const string &path) {
        return (sources && sources(path)) || FileExists(path);
    };
    // The program is package 0; a standard library directory becomes a
    // package the first time a module in it is reached.
    auto rootdir = DirOf(rootpath);
    ast.packages.push_back(Package { PathStem(rootpath), rootdir, false });
    LoadSidecar(ast.packages[0], true);
    auto stdlibpkg = [&](const string &dir) {
        for (size_t i = 0; i < ast.packages.size(); i++)
            if (ast.packages[i].stdlib && ast.packages[i].root == dir) return (int)i;
        ast.packages.push_back(Package { "stdlib", dir, true });
        return (int)ast.packages.size() - 1;
    };
    map<string, DeclaredPackage> declared;
    // A package is its directory: every .goose file under its root is its
    // own, and its native part is built in a directory named by that root.
    // Two packages cannot share one; the program can share its root with one.
    auto checkroot = [&](const string &name, const string &root) {
        for (size_t i = 1; i < ast.packages.size(); i++)
            if (!ast.packages[i].stdlib && ast.packages[i].root == root)
                throw CompileError { cat("the packages ", ast.packages[i].name, " and ", name,
                                         " have the same root, ", root,
                                         ": each package needs a directory of its own") };
    };
    // Loads a blessed package (§4.5) once, under its package name among the
    // declared ones: from where the compiler's build put it, or a release
    // beside the compiler, when it is compiled in, else from its source as a
    // declared package would be (a path in the table is relative to the
    // source tree the standard library is found in).
    auto loadblessed = [&](const BlessedEntry &be) -> int {
        auto it = declared.find(be.package);
        if (it != declared.end()) return it->second.pkg;
        auto builtin = BuiltinLookup(be.package);
        auto builtindir = builtin ? BuiltinSrcDir(*builtin, exedir) : string();
        PackageSource src;
        src.text = be.source;
        string root;
        if (builtin && PathExists(cat(builtindir, be.package, ".goose"))) {
            src.ispath = true;
            src.dir = root = builtindir;
        } else if (IsPathSource(be.source)) {
            auto rel = be.source.rfind("./", 0) == 0 ? be.source.substr(2) : be.source;
            for (auto &dir : stdlibdirs) {
                auto cand = cat(dir, "../", rel);
                if (PathExists(cat(cand, "/", be.package, ".goose"))) {
                    src.ispath = true;
                    src.dir = PackageDir(cand);
                    break;
                }
            }
            if (src.dir.empty())
                throw CompileError { cat("cannot find the blessed package ", be.package,
                                         " at ", be.source, " of the source tree") };
            root = PackageRoot(src, be.package);
        } else {
            src = ParsePackageSource(cat(be.source, "@", be.ref), "");
            root = PackageRoot(src, be.package);
        }
        checkroot(be.package, root);
        ast.packages.push_back(Package { be.package, root, false });
        auto &p = ast.packages.back();
        if (!src.ispath) p.cachekey = GitCacheKey(src);
        if (builtin && root == builtindir) p.builtin = BuiltinIndex(builtin);
        LoadSidecar(p, false);
        declared.emplace(be.package, DeclaredPackage { src, (int)ast.packages.size() - 1, 0 });
        return (int)ast.packages.size() - 1;
    };
    vector<pair<string, int>> queue = { { rootpath, 0 } };   // (path, its package).
    set<string> loaded = { rootpath };
    map<string, int> fileof;                 // Resolved path -> index in ast.sources.
    vector<vector<string>> importsof;        // Per source, the paths it imports.
    // An imported file's first import, where an error opening it is.
    map<string, pair<string, Import>> importedat;
    // The packages whose declaration, or blessed load, failed: what imports
    // them again was reported at that import.
    set<string> failedpkgs;
    while (!queue.empty()) {
        auto [path, pkg] = queue.back();
        queue.pop_back();
        auto contents = make_unique<string>();
        if (auto text = sources ? sources(path) : nullptr) {
            *contents = *text;
            StripBom(*contents);
        } else if (!LoadSource(path, *contents)) {
            auto it = importedat.find(path);
            if (it == importedat.end()) throw CompileError { cat("cannot open file: ", path) };
            ast.Report(ImportDiagnostic(it->second.first, it->second.second,
                                        cat("cannot open file: ", path)));
            continue;
        }
        auto fileidx = (int)ast.sources.size();
        ast.sources.emplace_back(path, std::move(contents));
        ast.filepkg.push_back(pkg);
        fileof[path] = fileidx;
        importsof.emplace_back();
        auto &[filename, source] = ast.sources.back();
        Parser parser(ast, filename, *source, fileidx);
        parser.ParseTop();
        for (auto &imp : parser.imports) {
            // The package this import declares or loads, where it does.
            string pkgname;
            try {
                auto imppkg = pkg;
                string imppath;
                if (!imp.source.empty()) {
                    if (failedpkgs.count(imp.path)) continue;
                    pkgname = imp.path;
                    PackageSource src;
                    try {
                        src = ParsePackageSource(imp.source, DirOf(path));
                    } catch (CompileError &e) {
                        ImportError(filename, imp, e.msg);
                    }
                    auto it = declared.find(imp.path);
                    if (fileidx == 0) {
                        // The root declares the package, and imports its entry.
                        if (it != declared.end())
                            ImportError(filename, imp, cat("the package ", imp.path,
                                                                " is declared twice"));
                        string root;
                        try {
                            root = PackageRoot(src, imp.path);
                            checkroot(imp.path, root);
                        } catch (CompileError &e) {
                            ImportError(filename, imp, e.msg);
                        }
                        ast.packages.push_back(Package { imp.path, root, false });
                        if (!src.ispath) ast.packages.back().cachekey = GitCacheKey(src);
                        LoadSidecar(ast.packages.back(), false);
                        auto dp = DeclaredPackage { src, (int)ast.packages.size() - 1,
                                                    imp.line.line };
                        it = declared.emplace(imp.path, dp).first;
                    } else {
                        // A requirement: satisfied by the root's declaration, or
                        // by the blessed table where the root declared nothing.
                        if (it == declared.end())
                            if (auto be = BlessedLookup(imp.path); be && be->package == imp.path) {
                                loadblessed(*be);
                                it = declared.find(imp.path);
                            }
                    }
                    if (it == declared.end()) {
                        // A requirement the root does not satisfy: the error is
                        // the line to add there.
                        ImportError(filename, imp,
                                    cat(ast.packages[pkg].name, " needs the package ", imp.path,
                                        ": add\n    import ", imp.path, " from \"",
                                        SourceForRoot(src, rootdir), "\";\nto ", rootpath,
                                        " (packages are declared by the root file only)"));
                    } else if (fileidx != 0 && !SameSource(it->second.source, src)) {
                        ImportError(filename, imp,
                                    cat(ast.packages[pkg].name, " needs the package ", imp.path,
                                        " from ", src.text, ", which ", rootpath, ":",
                                        it->second.line, " declared from a different source, ",
                                        it->second.source.text));
                    } else if (fileidx != 0 && it->second.source.ref != src.ref) {
                        ast.Warn(LocOf(imp.line),
                                 cat(ast.packages[pkg].name, " needs the package ", imp.path,
                                     " at ", src.ref, ", which ", rootpath, ":", it->second.line,
                                     " declares at ", it->second.source.ref));
                    }
                    imppkg = it->second.pkg;
                    // What a package requires links after it (§5.5).
                    if (fileidx != 0 && pkg != imppkg) {
                        auto &req = ast.packages[pkg].required;
                        if (std::find(req.begin(), req.end(), imppkg) == req.end())
                            req.push_back(imppkg);
                    }
                    imppath = cat(ast.packages[imppkg].root, imp.path, ".goose");
                } else if (imp.relative) {
                    imppath = cat(DirOf(path), imp.path, ".goose");
                } else {
                    // A file under this package's root; a module of a package the
                    // root declared (`import pkg;` is its entry, `import pkg.sub;`
                    // its sub.goose); a blessed name, its package loaded as if
                    // the root had declared it (§4.5); the standard library.
                    auto local = cat(ast.packages[pkg].root, imp.path, ".goose");
                    auto first = imp.path.substr(0, imp.path.find('/'));
                    auto rest = imp.path.size() > first.size() ? imp.path.substr(first.size() + 1)
                                                               : first;
                    auto it = declared.find(first);
                    // A package's own name, from inside it, is its own file.
                    if (it != declared.end() && it->second.pkg == pkg) it = declared.end();
                    if (it == declared.end() && failedpkgs.count(first)) continue;
                    auto blessed = it == declared.end() && !available(local) ? BlessedLookup(first)
                                                                               : nullptr;
                    if (blessed) pkgname = blessed->package;
                    if (it != declared.end()) {
                        if (available(local))
                            ImportError(filename, imp,
                                        cat(imp.path, " is both a file of this package (", local,
                                            ") and the declared package ", first, "'s module"));
                        imppkg = it->second.pkg;
                        imppath = cat(ast.packages[imppkg].root, rest, ".goose");
                    } else if (blessed) {
                        try {
                            imppkg = loadblessed(*blessed);
                        } catch (CompileError &e) {
                            ImportError(filename, imp, e.msg);
                        }
                        imppath = cat(ast.packages[imppkg].root, rest, ".goose");
                    } else {
                        imppath = local;
                        if (!available(local)) {
                            for (auto &dir : stdlibdirs) {
                                auto cand = cat(dir, imp.path, ".goose");
                                if (available(cand)) {
                                    imppath = cand;
                                    imppkg = stdlibpkg(dir);
                                    break;
                                }
                            }
                            // Not found: where it was looked for, the standard
                            // library being the directories that hold std.goose.
                            if (imppath == local) {
                                auto name = imp.path;
                                for (auto &c : name) if (c == '/') c = '.';
                                auto msg = cat("cannot find the module ", name,
                                               ", looked for\n    ",
                                               ForwardSlashes(AbsolutePath(local)));
                                auto havestd = false;
                                for (auto &dir : stdlibdirs)
                                    if (FileExists(cat(dir, "std.goose"))) {
                                        havestd = true;
                                        auto cand = cat(dir, imp.path, ".goose");
                                        Append(msg, "\n    ", ForwardSlashes(AbsolutePath(cand)));
                                    }
                                if (!havestd) {
                                    Append(msg, "\nand found no standard library, looking in");
                                    for (auto &dir : stdlibdirs)
                                        Append(msg, "\n    ", ForwardSlashes(AbsolutePath(dir)));
                                    Append(msg, "\nset --stdlib or GOOSE_STDLIB to its directory");
                                }
                                ImportError(filename, imp, msg);
                            }
                        }
                    }
                }
                importsof[fileidx].push_back(imppath);
                ast.imports.push_back({ imp.line, imp.end, imppath });
                if (loaded.insert(imppath).second) {
                    queue.push_back({ imppath, imppkg });
                    importedat.emplace(imppath, make_pair(filename, imp));
                }
            } catch (CompileError &e) {
                if (e.diags.empty()) ast.Report(ImportDiagnostic(filename, imp, e.msg));
                for (auto &d : e.diags) ast.Report(d);
                if (!pkgname.empty() && !declared.count(pkgname)) failedpkgs.insert(pkgname);
            }
        }
    }
    // A namespace alias's target must be a namespace some file declares,
    // which only now are all known. Where an error came first, a file that
    // would have declared it may be the one that failed to load or parse,
    // so the target is not reported as well. An alias may take the name of
    // a namespace: it holds in its own file alone, which then reaches that
    // namespace only through an alias of another name.
    if (ast.errors.empty())
        for (auto &a : ast.nsaliases) {
            if (ast.FindNS(a.target)) continue;
            Diagnostic d;
            d.where = LocOf(a.targetline);
            d.where.endline = a.targetline.line;
            d.where.endcol = a.targetline.col + (int)a.target.size();
            d.message = cat("unknown namespace ", a.target, " in namespace alias ", a.name);
            ast.Report(d);
        }
    // Globals initialize in import order: everything a file imports runs before
    // the file's own, so a global initializer may name an imported global
    // (`let IDENT = Xf { ..., t: float3_0 }`). Files parse in worklist order,
    // which is not that, so rank them by a post-order walk of the import graph
    // and stable-sort the initialization list by rank. A file in an import
    // cycle is visited once, and its rank is then whatever the walk reached
    // first, which is all that order can mean there.
    vector<int> rank(ast.sources.size(), 0);
    vector<char> state(ast.sources.size(), 0);   // 0 unvisited, 1 on the stack, 2 ranked.
    auto next = 0;
    std::function<void(int)> visit = [&](int f) {
        if (state[f]) return;
        state[f] = 1;
        for (auto &p : importsof[f]) {
            auto it = fileof.find(p);
            if (it != fileof.end()) visit(it->second);
        }
        state[f] = 2;
        rank[f] = next++;
    };
    for (size_t i = 0; i < ast.sources.size(); i++) visit((int)i);
    std::stable_sort(ast.globals.begin(), ast.globals.end(),
                     [&](VarDecl *a, VarDecl *b) {
                         return rank[a->line.fileidx] < rank[b->line.fileidx];
                     });
    // A sidecar's dylibs entry names a library some extern block declares
    // (§7.10): the program's, one in any package it uses; a package's, one
    // of its own. A package's blocks are those of all its files, including
    // modules this program does not import, which only a scan of them finds
    // (PackageExternNames); it is made only for a name no parsed block has.
    vector<set<string>> scanned(ast.packages.size());
    vector<bool> isscanned(ast.packages.size());
    auto scannedlibs = [&](size_t p) -> const set<string> & {
        if (!isscanned[p]) {
            PackageExternNames(ast, (int)p, &scanned[p]);
            isscanned[p] = true;
        }
        return scanned[p];
    };
    for (size_t p = 0; p < ast.packages.size(); p++) {
        auto &pkg = ast.packages[p];
        for (auto &d : pkg.dylibs) {
            auto found = false;
            for (auto sf : ast.functions)
                if (sf->dylib == d.name && (p == 0 || ast.filepkg[sf->line.fileidx] == (int)p))
                    found = true;
            for (size_t q = 1; q < ast.packages.size() && !found; q++)
                if ((p == 0 || q == p) && !ast.packages[q].stdlib && ast.packages[q].builtin < 0 &&
                    !ast.packages[q].root.empty() && scannedlibs(q).count(d.name))
                    found = true;
            if (!found)
                throw CompileError { cat(pkg.sidecar, ": dylibs maps ", d.name, ", which no "
                                         "extern block ", p == 0 ? "in the program" : "of the package",
                                         " names") };
        }
    }
}


static const char *runtimefiles[] = { "runtime.h", "runtime_impl.h", "runtime_threads.h",
                                      "runtime_ext.h", "runtime_os.h", "goose.h", "jit_c.h" };

static string RuntimeSections(std::initializer_list<const char *> names) {
    string s;
    for (auto name : names)
        for (auto &rf : runtime_files)
            if (string_view(rf.name) == name)
                Append(s, "/* ==== ", rf.name, " ==== */\n", rf.text, "\n");
    return s;
}

// What a separately built program and its runtime object must agree on: a
// hash of the runtime's text, which names the runtime's entry point.
string RuntimeVersion() {
    uint64_t h = 14695981039346656037ull;
    for (auto &rf : runtime_files)
        for (auto c : string_view(rf.text)) h = (h ^ (uint8_t)c) * 1099511628211ull;
    char buf[17];
    snprintf(buf, sizeof(buf), "%012llx", (unsigned long long)(h >> 16));
    return buf;
}

// The runtime object's C (goose --emit-runtime): the runtime that programs
// written with -o declare extern, for any program this compiler writes.
string RuntimeObjectSource() {
    return cat("/* The Goose runtime, written by `goose --emit-runtime`. Do not edit.\n"
               "   Compile it once, with the C compiler and flags of the programs it is\n"
               "   for, and link the object with every program `goose -o` writes (all\n"
               "   but --standalone ones). It needs no -D: a program hands the runtime\n"
               "   its configuration as it starts. A program from another version of\n"
               "   the compiler fails to link against it, missing gs_rt_start_<version>. */\n\n"
               "#define GS_SEPARATE_RUNTIME 1\n#define GS_RUNTIME_OBJECT 1\n"
               "#define GS_NEED_THREADS 1\n#define GS_RUNTIME_VERSION ", RuntimeVersion(),
               "\n\n", RuntimeSections({ "runtime.h", "runtime_impl.h", "runtime_threads.h",
                                          "runtime_ext.h", "runtime_os.h" }));
}


// A size with an optional K, M, G or T suffix (--stack-reserve).
bool ParseSize(string s, uint64_t &out) {
    if (!s.empty() && toupper((unsigned char)s.back()) == 'B') s.pop_back();
    if (s.empty()) return false;
    uint64_t mult = 1;
    switch (toupper((unsigned char)s.back())) {
        case 'K': mult = 1ull << 10; s.pop_back(); break;
        case 'M': mult = 1ull << 20; s.pop_back(); break;
        case 'G': mult = 1ull << 30; s.pop_back(); break;
        case 'T': mult = 1ull << 40; s.pop_back(); break;
    }
    if (s.empty() || s.size() > 18 || s.find_first_not_of("0123456789") != string::npos)
        return false;
    auto n = strtoull(s.c_str(), nullptr, 10);
    if (n > UINT64_MAX / mult) return false;
    out = n * mult;
    return true;
}

// The value of a runtime configuration macro as runtime.h spells its
// defaults and a -D may: an integer with C suffixes, or `(N << M)`.
bool ParseConfigValue(string s, uint64_t &out) {
    auto strip = [](string &t) {
        while (!t.empty() && isspace((unsigned char)t.back())) t.pop_back();
        size_t i = 0;
        while (i < t.size() && isspace((unsigned char)t[i])) i++;
        t.erase(0, i);
    };
    strip(s);
    while (s.size() >= 2 && s.front() == '(' && s.back() == ')') {
        s = s.substr(1, s.size() - 2);
        strip(s);
    }
    auto num = [&](string t, uint64_t &v) {
        strip(t);
        while (!t.empty() && (tolower((unsigned char)t.back()) == 'u' ||
                              tolower((unsigned char)t.back()) == 'l'))
            t.pop_back();
        if (t.empty() || t.size() > 19 || t.find_first_not_of("0123456789") != string::npos)
            return false;
        v = strtoull(t.c_str(), nullptr, 10);
        return true;
    };
    if (auto sh = s.find("<<"); sh != string::npos) {
        uint64_t a, b;
        if (!num(s.substr(0, sh), a) || !num(s.substr(sh + 2), b) || b > 63) return false;
        out = a << b;
        return true;
    }
    return num(s, out);
}

// The data stack configuration the generated program compiles with, for
// the --stacks report: the runtime's defaults (runtime.h), then the -D
// given, --stack-reserve's among them. A -D the compiler cannot read keeps
// the default in the report; the C compiler sees it either way.
CodeGen::StackConfig StackConfigOf(const vector<string> &cdefines) {
    string_view runtime;
    for (auto &rf : runtime_files)
        if (string_view(rf.name) == "runtime.h") runtime = rf.text;
    auto value = [&](const char *name, uint64_t &out) {
        auto key = cat("#define ", name, " ");
        if (auto at = runtime.find(key); at != string_view::npos) {
            auto line = runtime.substr(at + key.size());
            line = line.substr(0, line.find('\n'));
            if (auto c = line.find("/*"); c != string_view::npos) line = line.substr(0, c);
            ParseConfigValue(string(line), out);
        }
        for (auto &d : cdefines) {
            auto eq = d.find('=');
            if (d.substr(0, eq) == name)
                ParseConfigValue(eq == string::npos ? string("1") : d.substr(eq + 1), out);
        }
    };
    CodeGen::StackConfig cfg { 0, 0, 0, 0 };
    uint64_t maxstacks = 0;
    value("GS_STACK_RESERVE", cfg.reserve);
    value("GS_STACK_GAP", cfg.gap);
    value("GS_STACK_BUDGET", cfg.budget);
    value("GS_MAX_STACKS", maxstacks);
    cfg.maxstacks = (int64_t)maxstacks;
    return cfg;
}


int RunOnCompilerStack(const function<int()> &fn);


static int compile_body(const goose_frontend_options *o, string &c_code, string &header, string &error) {
    if (!o || !o->filename) {
        error = "goose_frontend_compile: filename is required";
        return 1;
    }
    string filename = o->filename;
    string exe = o->exe_path ? o->exe_path : "";
    string stdlibdir = o->stdlib_dir ? o->stdlib_dir : "";
    bool standalone = o->standalone != 0;
    bool debuginfo = o->debug_info != 0;
    bool debug = o->debug != 0 || debuginfo;
    bool library = o->library != 0;
    int optlevel = o->opt_level < 0 ? (debuginfo ? 0 : DEFAULTOPTLEVEL) : o->opt_level;
    vector<string> cdefines;
    if (debug) cdefines.push_back("GS_DEBUG=1");
    for (size_t i = 0; o->defines && i < o->define_count; ++i) cdefines.push_back(o->defines[i]);
    vector<string> includes;
    for (size_t i = 0; o->includes && i < o->include_count; ++i) includes.push_back(o->includes[i]);

    string source_copy;
    SourceProvider sources;
    if (o->source) {
        source_copy.assign(o->source, o->source_len);
        sources = [&](const string &path) -> const string * {
            return path == filename ? &source_copy : nullptr;
        };
    }

    Ast ast;
    vector<Diagnostic> diagnostics;
    ast.sink = [&](const Diagnostic &d) { diagnostics.push_back(d); };
    auto stdlibdirs = StdlibDirs(stdlibdir, exe);
    ParseProgram(ast, filename, stdlibdirs, DirOf(exe), sources);
    if (!ast.errors.empty()) {
        for (auto &d : ast.errors) error += d.text + "\n";
        return 1;
    }
    ResolveTypeNames(ast);
    if (!ast.errors.empty()) {
        for (auto &d : ast.errors) error += d.text + "\n";
        return 1;
    }
    TypeCheckProgram(ast, library, false);
    if (!ast.errors.empty()) {
        for (auto &d : ast.errors) error += d.text + "\n";
        return 1;
    }
    Optimizer opt(ast, optlevel);
    BCE bce(ast);
    bce.RunAll();
    if (!bce.checkfreefails.empty()) throw bce.CheckfreeError();
    for (auto &pkg : ast.packages)
        includes.insert(includes.end(), pkg.cheaders.begin(), pkg.cheaders.end());
    string_view runtime_ext_text;
    for (auto &rf : runtime_files)
        if (string_view(rf.name) == "runtime_ext.h") runtime_ext_text = rf.text;
    auto stackcfg = StackConfigOf(cdefines);
    CodeGen cg(ast, runtime_ext_text, includes, false, library, false,
               stackcfg.maxstacks, false, debuginfo);
    auto assemble = [&](bool separate, bool embedded) {
        string out = cat("/* Generated by the Goose compiler from ", filename,
                         ". Do not edit.\n"
                         "   Names from the program carry a _g suffix, which keeps them clear of\n"
                         "   the C keywords, of the runtime's gs_ names and of whatever this\n"
                         "   platform's headers declare; a namespaced name ns::x is ns_x_g followed\n"
                         "   by the namespace's length. An --include header names them that way.",
                         separate ? "\n   Link it with the runtime that `goose --emit-runtime` "
                                    "writes. */\n\n#define GS_SEPARATE_RUNTIME 1\n"
                                  + (embedded ? string() :
                                     "#define GS_RUNTIME_VERSION " + RuntimeVersion() + "\n")
                                  : " */\n\n",
                         cg.predefs);
        for (auto &d : cdefines) {
            auto eq = d.find('=');
            Append(out, "#define ", eq == string::npos ? d : d.substr(0, eq), " ",
                   eq == string::npos ? string("1") : d.substr(eq + 1), "\n");
        }
        if (embedded)
            Append(out, "#define GS_EMBEDDED_JIT 1\n",
                   RuntimeSections({ "jit_c.h" }));
        if (separate)
            Append(out, RuntimeSections({ "runtime.h" }), cg.head,
                   RuntimeSections({ "runtime_ext.h" }), cg.result);
        else
            Append(out, RuntimeSections({ "runtime.h", "runtime_impl.h", "runtime_threads.h" }),
                   cg.head, RuntimeSections({ "runtime_ext.h", "runtime_os.h" }), cg.result);
        if (embedded)
            Append(out, "\nvoid gs_jit_cleanup(void) { gs_aligned_free(gs_stks); gs_stks = NULL; "
                        "gs_nstks = 0; }\n");
        if (debuginfo) {
            auto cfile = filename + ".c";
            out = CodeGen::ResetLines(out, cfile);
        }
        return out;
    };
    c_code = assemble(!standalone, false);
    if (o->want_header || library) header = cg.ExportHeader();
    return 0;
}

int CompileFrontend(const goose_frontend_options *o, string &c_code, string &header, string &error) {
    try {
        int code = 1;
        RunOnCompilerStack([&]() -> int {
            code = compile_body(o, c_code, header, error);
            return 0;
        });
        return code;
    } catch (CompileError &e) {
        error = e.msg;
        for (auto &d : e.diags) {
            if (!d.text.empty()) error += "\n" + d.text;
        }
        return 1;
    } catch (std::exception &e) {
        error = e.what();
        return 1;
    } catch (...) {
        error = "unknown compiler error";
        return 1;
    }
}

}  // namespace goose

// The thread the compile runs on. The system headers come after the whole
// compiler, so that none of their macros reach it.
#ifdef _WIN32
    #define WIN32_LEAN_AND_MEAN
    #define NOMINMAX
    #include <windows.h>
    #include <process.h>
#else
    #include <pthread.h>
#endif

namespace goose {

constexpr size_t COMPILERSTACK = (size_t)64 << 20;
constexpr size_t STACKHEADROOM = (size_t)4 << 20;

struct CompilerThread {
    const function<int()> &fn;
    int code = 0;
    exception_ptr failure;
    void Run() {
        stackfloor = StackPointer() - (COMPILERSTACK - STACKHEADROOM);
        try { code = fn(); } catch (...) { failure = current_exception(); }
    }
};

#ifdef _WIN32
static unsigned __stdcall CompilerThreadMain(void *t) {
    ((CompilerThread *)t)->Run();
    return 0;
}
#else
static void *CompilerThreadMain(void *t) {
    ((CompilerThread *)t)->Run();
    return nullptr;
}
#endif

int RunOnCompilerStack(const function<int()> &fn) {
    CompilerThread t { fn };
    #ifdef _WIN32
        auto h = (HANDLE)_beginthreadex(nullptr, (unsigned)COMPILERSTACK, CompilerThreadMain,
                                         &t, STACK_SIZE_PARAM_IS_A_RESERVATION, nullptr);
        if (!h) return fn();
        WaitForSingleObject(h, INFINITE);
        CloseHandle(h);
    #else
        pthread_attr_t attr;
        pthread_t th;
        if (pthread_attr_init(&attr)) return fn();
        auto failed = pthread_attr_setstacksize(&attr, COMPILERSTACK) ||
                      pthread_create(&th, &attr, CompilerThreadMain, &t);
        pthread_attr_destroy(&attr);
        if (failed) return fn();
        pthread_join(th, nullptr);
    #endif
    if (t.failure) rethrow_exception(t.failure);
    return t.code;
}

}  // namespace goose

extern "C" int goose_frontend_compile(const goose_frontend_options *options,
                                      goose_frontend_result *result) {
    if (!result) return 1;
    *result = goose_frontend_result {};
    std::string c_code, header, error;
    int status = goose::CompileFrontend(options, c_code, header, error);
    auto dup = [](const std::string &s, char **out, size_t *len) {
        if (s.empty()) { *out = nullptr; *len = 0; return; }
        char *p = (char *)malloc(s.size() + 1);
        if (!p) return;
        memcpy(p, s.data(), s.size());
        p[s.size()] = 0;
        *out = p;
        *len = s.size();
    };
    if (status == 0) {
        dup(c_code, &result->c_code, &result->c_code_len);
        dup(header, &result->header, &result->header_len);
        if ((!c_code.empty() && !result->c_code) || (!header.empty() && !result->header)) status = 1;
    }
    if (status != 0) dup(error, &result->error, &result->error_len);
    return status;
}

extern "C" void goose_frontend_result_free(goose_frontend_result *result) {
    if (!result) return;
    free(result->c_code);
    free(result->header);
    free(result->error);
    *result = goose_frontend_result {};
}
