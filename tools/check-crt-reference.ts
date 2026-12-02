import { resolve } from "node:path";
import { writeFileSync } from "node:fs";

const directory = process.argv[2];
if (!directory) throw new Error("usage: check-crt-reference.ts ARTIFACT_DIRECTORY");
const result = Bun.spawnSync(["git", "show", "10b1630ff727:vice/src/arch/gtk3/opengl_renderer.c"], { stdout: "pipe", stderr: "inherit" });
if (result.exitCode) throw new Error("reference revision unavailable");
const source = result.stdout.toString();
for (const name of ["vertex", "afterglow", "glow", "screen"]) {
    const symbol = `crt_${name}_source`;
    const block = source.split(`static const char ${symbol}[] =`)[1]?.split(/^\s*\/\*\*/m)[0];
    if (!block) throw new Error(`missing ${symbol}`);
    const text = [...block.matchAll(/^\s*("(?:\\.|[^"\\])*")/gm)].map(match => JSON.parse(match[1])).join("");
    if (!text.startsWith("#version 150")) throw new Error(`invalid ${symbol}`);
    writeFileSync(resolve(directory, `${symbol}.glsl`), text);
}
