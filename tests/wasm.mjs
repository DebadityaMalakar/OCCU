import assert from "node:assert/strict";
import { readFile } from "node:fs/promises";

const binary = await readFile(process.argv[2] ?? "build/occu.wasm");
const encoder = new TextEncoder();
const decoder = new TextDecoder();
let memory, cursor, input, readOffset, output;

function reserve(size) {
  const address = Math.ceil(cursor / 16) * 16;
  const end = address + size;
  if (end > memory.buffer.byteLength) {
    memory.grow(Math.ceil((end - memory.buffer.byteLength) / 65536));
  }
  cursor = end;
  return address;
}

const { instance } = await WebAssembly.instantiate(binary, {
  occu: {
    reserve,
    release() {},
    read(address, size) {
      const chunk = input.subarray(readOffset, readOffset + size);
      new Uint8Array(memory.buffer, address, chunk.length).set(chunk);
      readOffset += chunk.length;
      return chunk.length;
    },
    write(address, size) {
      output += decoder.decode(new Uint8Array(memory.buffer, address, size));
      return size;
    },
    clock_ns: () => process.hrtime.bigint(),
  },
});

const exports = instance.exports;
memory = exports.memory;

function run(args, stdin = "") {
  cursor = exports.__heap_base.value;
  input = encoder.encode(stdin);
  readOffset = 0;
  output = "";
  const argv = reserve((args.length + 1) * 4);
  args.forEach((arg, i) => {
    const bytes = encoder.encode(arg + "\0");
    const address = reserve(bytes.length);
    new Uint8Array(memory.buffer, address, bytes.length).set(bytes);
    new DataView(memory.buffer).setUint32(argv + i * 4, address, true);
  });
  new DataView(memory.buffer).setUint32(argv + args.length * 4, 0, true);
  const status = exports.occu_main(args.length, argv);
  return { status, output };
}

assert.deepEqual(run(["occu", "--memory-budget", "1M", "2^128"]),
  { status: 0, output: "340282366920938463463374607431768211456\n" });
assert.deepEqual(run(["occu", "--memory-budget", "1M", "--mode", "lookup", "--table-bits", "4", "123*456"]),
  { status: 0, output: "56088\n" });
assert.deepEqual(run(["occu", "--memory-budget", "1M", "3/0"]),
  { status: 1, output: "error: division by zero\n" });
assert.deepEqual(run(["occu", "--memory-budget", "1M", "--repl"], "-5 % 2\n(1+2)*3\n"),
  { status: 0, output: "-1\n9\n" });
console.log("wasm32 arithmetic, lookup, errors and buffered input passed");
