import { mkdirSync, readFileSync, writeFileSync } from "node:fs";
import { resolve, dirname } from "node:path";
import { createHash } from "node:crypto";

const root = resolve(import.meta.dir, "..");
const source = resolve(root, "vice/data/Metal/crt.hlsl");
const canonical = readFileSync(source, "utf8");
const notice = canonical.match(/^\/\*[\s\S]*?\*\/\n/)?.[0];
if (!notice?.includes("SPDX-License-Identifier: GPL-2.0-or-later") || !notice.includes("Jarkko Lehti"))
    throw new Error("canonical shader must retain its GPL licence and Jarkko Lehti credit");
const generated = resolve(root, "vice/data/Metal/generated");
const args = process.argv.slice(2);
const check = args.includes("--check");
const workIndex = args.indexOf("--work");
if (workIndex < 0 || !args[workIndex + 1]) throw new Error("--work requires an artifact directory");
const work = resolve(args[workIndex + 1]);
mkdirSync(work, { recursive: true });
const glslang = process.env.GLSLANG_VALIDATOR || "glslangValidator";
const cross = process.env.SPIRV_CROSS || "spirv-cross";
const hashes: Record<string, string> = {};
function hash(text: string) { return createHash("sha256").update(text).digest("hex"); }
function run(command: string[]) {
    const result = Bun.spawnSync(command, { stdout: "pipe", stderr: "pipe" });
    if (result.exitCode) throw new Error(`${command.join(" ")}\n${result.stdout}\n${result.stderr}`);
    return result.stdout.toString();
}
if (!run([glslang, "--version"]).includes("16.7.0")) throw new Error("glslang 16.7.0 required");
function emit(name: string, text: string) {
    if (name.endsWith('.es.glsl')) {
        text = text.replace(/^(#version[^\n]*\n)/, `$1${notice}`).trimEnd() + "\n";
    } else if (/\.(metal|glsl|h)$/.test(name)) text = notice + text.trimEnd() + "\n";
    hashes[name] = hash(text);
    const path = resolve(generated, name);
    if (check) {
        if (readFileSync(path, "utf8") !== text) throw new Error(`stale shader: ${path}`);
    } else {
        mkdirSync(dirname(path), { recursive: true });
        writeFileSync(path, text);
    }
}
const entries = ["vs_main", "ps_afterglow", "ps_glow_h", "ps_glow_v", "ps_screen"];
let header = "";
for (const entry of entries) {
    const stage = entry === "vs_main" ? "vert" : "frag";
    for (const gl of [false, true]) {
        const spv = resolve(work, `${entry}${gl ? "-gl" : ""}.spv`);
        run([glslang, "-D", "-V", "-Od", "--hlsl-offsets", "-S", stage, "-e", entry,
            ...(gl ? ["--define-macro", "VICE_OPENGL=1"] : []), source, "-o", spv]);
        if (!gl) {
            emit(`${entry}.metal`, run([cross, spv, "--msl", "--msl-version", "20100",
                "--msl-decoration-binding", "--rename-entry-point", entry, `vice_crt_${entry}`, stage]));
        } else {
            for (const es of [false, true]) {
                const text = run([cross, spv, "--version", es ? "300" : "150", es ? "--es" : "--no-es", "--no-420pack-extension"]);
                emit(`${entry}${es ? ".es" : ""}.glsl`, text);
                if (!es) header += `static const char crt_${entry}_source[] =\n${text.split(/(?<=\n)/).filter(Boolean).map(line => `    ${JSON.stringify(line)}`).join("\n")};\n`;
            }
        }
    }
}
const hlsl = readFileSync(source, "utf8");
header += `static const char shader_source[] =\n${hlsl.split(/(?<=\n)/).filter(Boolean).map(line => `    ${JSON.stringify(line)}`).join("\n")};\n`;
emit("crt_sources.h", header);
emit("manifest.json", JSON.stringify({ source: hash(hlsl), glslang: "16.7.0", spirvCross: "1.4.363.0", files: { ...hashes } }, null, 2) + "\n");
console.log(check ? "CRT generated shaders match source" : "CRT shaders generated");
