#!/usr/bin/env python3
# Which of the pipelines a run makes metal2vulkan (steelbrain/metal2vulkan, a separate component: its `metal2vulkan`
# command, never its source, is used here) compiles: every library, function and pipeline in a record (relay.py's
# RELAY_RECORD or tee.py's), each distinct pipeline compiled once by the command for one device, and its answer kept.
#
#   m2v_coverage.py <metal2vulkan command> <profile.json> <tables> <out dir> <record>...
#     <tables>: Metal's enumerations, lines of `<enum> <metal2vulkan's name> <raw value> <Metal's name>`, from its tree:
#       grep -hE '^\s+\w+ = "MTL\w+" \{|^\s+\w+ = [0-9]+, "MTL\w+";' crates/metal2vulkan/src/metal/generated.rs \
#         crates/metal2vulkan-air/src/metal/generated.rs | awk '/= "MTL/ {t=$1; next} {gsub(/[,;"]/,""); print t, $1, $3, $4}'
# A render pipeline whose fragment function is in another library than its vertex function (Core Animation's are,
# a library a function) is counted apart: the command compiles from one library.
#
# <out dir>/coverage.txt: one line per pipeline (compiled, FALLBACK with the feature it names, or failed with the
# first line of why) and a count by answer at the end. The libraries are Apple's: the out dir stays in the lease.
import collections, hashlib, json, os, struct, subprocess, sys

HEADER = struct.Struct("<IIQ")
LIB_NEW, FUNC_NEW, CPS_NEW, RPS_NEW = 15, 16, 17, 19


class Reader:
    def __init__(self, data):
        self.data, self.at = data, 0

    def take(self, fmt):
        value = struct.unpack_from("<" + fmt, self.data, self.at)
        self.at += struct.calcsize("<" + fmt)
        return value if len(value) > 1 else value[0]

    def bytes(self, count):
        value = self.data[self.at:self.at + count]
        self.at += count
        return value


def messages(path):
    with open(path, "rb") as f:
        while True:
            header = f.read(16)
            if len(header) < 16:
                return
            operation, size, _ = HEADER.unpack(header)
            yield operation, f.read(size)


def load_tables(path):
    tables, metal = collections.defaultdict(dict), collections.defaultdict(dict)
    for line in open(path):
        kind, name, raw, metal_name = line.split()
        tables[kind].setdefault(int(raw), name)
        metal[kind].setdefault(int(raw), metal_name)
    return tables, metal


def pixel_format(metal, raw):
    return metal["PixelFormat"].get(raw, "MTLPixelFormat%d" % raw)[len("MTLPixelFormat"):]


# a constant's value as the command takes it: components of the type metal2vulkan names, comma-separated
SCALARS = {"Bool": ("?", 1), "Char": ("b", 1), "UChar": ("B", 1), "Short": ("h", 2), "UShort": ("H", 2), "Int": ("i", 4),
           "UInt": ("I", 4), "Long": ("q", 8), "ULong": ("Q", 8), "Half": ("e", 2), "Float": ("f", 4)}


def constant_text(type_name, value):
    base, lanes = type_name, 1
    if type_name[-1] in "234" and type_name[:-1] in SCALARS:
        base, lanes = type_name[:-1], int(type_name[-1])
    if base not in SCALARS:
        return None
    fmt, width = SCALARS[base]
    parts = []
    for i in range(lanes):
        v = struct.unpack_from("<" + fmt, value, i * width)[0]
        parts.append(("true" if v else "false") if base == "Bool" else repr(v))
    return ",".join(parts)


def main():
    command, profile, tables_path, out = sys.argv[1:5]
    records = sys.argv[5:]
    tables, metal = load_tables(tables_path)
    os.makedirs(out, exist_ok=True)
    libraries, functions, pipelines = {}, {}, collections.OrderedDict()
    for record in records:
        for operation, payload in messages(record):
            r = Reader(payload)
            if operation == LIB_NEW:
                library, length = r.take("QQ")
                data = r.bytes(length)
                digest = hashlib.sha256(data).hexdigest()[:16]
                path = os.path.join(out, "lib-%s.metallib" % digest)
                if not os.path.exists(path):
                    open(path, "wb").write(data)
                libraries[library] = path
            elif operation == FUNC_NEW:
                function, library, name_length, count = r.take("QQII")
                name = r.bytes(name_length).decode()
                constants = []
                for _ in range(count):
                    index, kind, size, constant_name_length = r.take("IIII")
                    constant_name = r.bytes(constant_name_length).decode()
                    value = r.bytes(size)
                    type_name = tables["DataType"].get(kind, "?%d" % kind)
                    text = constant_text(type_name, value)
                    key = constant_name if index == 0xFFFFFFFF else str(index)
                    constants.append("%s:%s:%s" % (key, type_name, text) if text is not None else "%s:%s:?" % (key, type_name))
                functions[function] = (libraries.get(library), name, tuple(constants))
            elif operation == CPS_NEW:
                _, function = r.take("QQ")
                f = functions.get(function)
                if f:
                    args = ["--function", f[1]] + [a for c in f[2] for a in ("--constant", c)]
                    pipelines.setdefault((f[0], tuple(args)), "kernel %s" % f[1])
            elif operation == RPS_NEW:
                _, vertex, fragment = r.take("QQQ")
                args, names = [], []
                v, fr = functions.get(vertex), functions.get(fragment)
                if not v:
                    continue
                args += ["--function", v[1]] + [a for c in v[2] for a in ("--constant", c)]
                names.append(v[1])
                if fr and fr[0] != v[0]:
                    pipelines.setdefault((v[0], ("two libraries", v[1], fr[1])), "render %s + %s" % (v[1], fr[1]))
                    continue
                if fr:
                    args += ["--fragment", fr[1]] + [a for c in fr[2] for a in ("--constant", c)]
                    names.append(fr[1])
                for i in range(8):
                    fields = r.take("IIIIIIIIII")
                    if fields[0]:
                        args += ["--color-format", "%d:%s" % (i, pixel_format(metal, fields[0]))]
                depth, stencil, samples, _, _, raster, _ = r.take("IIIIIII")
                if depth:
                    args += ["--depth-format", pixel_format(metal, depth)]
                if stencil:
                    args += ["--stencil-format", pixel_format(metal, stencil)]
                if samples > 1:
                    args += ["--raster-samples", str(samples)]
                has_descriptor, layouts, attributes = r.take("III")
                descriptor = {"layouts": {}, "attributes": {}}
                for _ in range(layouts):
                    index, stride, step, rate = r.take("IIII")
                    descriptor["layouts"][str(index)] = {"stride": None if stride == 0xFFFFFFFF else stride,
                                                         "step_function": tables["VertexStepFunction"].get(step, "PerVertex"),
                                                         "step_rate": rate}
                for _ in range(attributes):
                    index, kind, offset, buffer = r.take("IIII")
                    descriptor["attributes"][str(index)] = {"format": tables["VertexFormat"].get(kind, str(kind)),
                                                            "offset": offset, "buffer_index": buffer}
                if has_descriptor:
                    args += ["--vertex-descriptor", json.dumps(descriptor, sort_keys=True)]
                pipelines.setdefault((v[0], tuple(args)), "render %s" % " + ".join(names))
    answers = collections.Counter()
    lines = []
    for n, ((library, args), label) in enumerate(pipelines.items()):
        args = list(args)
        if "--vertex-descriptor" in args:
            i = args.index("--vertex-descriptor")
            path = os.path.join(out, "vd-%d.json" % n)
            open(path, "w").write(args[i + 1])
            args[i + 1] = path
        if library is None:
            answer = "failed: no library"
        elif args and args[0] == "two libraries":
            answer = "two libraries: not compiled"
        else:
            run = subprocess.run([command, library, os.path.join(out, "p%d.spv" % n), "--profile", profile] + args,
                                 capture_output=True, text=True, timeout=300)
            text = (run.stdout + run.stderr).strip()
            first = text.splitlines()[0] if text else ""
            if run.returncode == 0:
                answer = "compiled"
            elif "FALLBACK" in text:
                answer = "FALLBACK: " + first
            else:
                answer = "failed: " + first
        kind = answer.split(":")[0]
        answers[kind] += 1
        lines.append("%s\t%s\t%s" % (label, os.path.basename(library or "-"), answer))
    with open(os.path.join(out, "coverage.txt"), "w") as f:
        f.write("\n".join(lines) + "\n")
        f.write("\n%d pipelines: %s\n" % (len(pipelines), ", ".join("%s %d" % kv for kv in answers.most_common())))
    print("%d libraries, %d functions, %d pipelines: %s" % (len(set(libraries.values())), len(functions), len(pipelines),
                                                            ", ".join("%s %d" % kv for kv in answers.most_common())))


if __name__ == "__main__":
    main()
