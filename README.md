# tree-sitter-xmake

Lua grammar for tree-sitter plus xmake's block declarations. A fork of [tree-sitter-lua](https://github.com/tree-sitter-grammars/tree-sitter-lua) used by the [xmake Zed extension](https://github.com/xmake-io/xmake-zed).

- Lua 5.x
- LuaJIT 2.x

## What xmake adds

xmake's DSL is plain Lua with one difference: a declaration opens a block.

```lua
package("zlib")
    set_homepage("https://zlib.net")
    add_deps("cmake")
```

Lua reads `package("zlib")` as an ordinary call, so the body stays at the top level of the file and nothing can fold, indent or outline it. The fork adds an `xmake_block` node for `package`, `target`, `option`, `rule`, `task`, `toolchain`, `plugin`, `addon`, `template` and `group`:

- the opener is recognised in the external scanner by name followed by `(`, so `package:add(...)` inside a hook and `function (package)` keep working as identifiers;
- the block ends at the next opener, at its `*_end()` call (`package_end()`, `target_end()`, ...), or at the end of the enclosing block, which is how xmake itself scopes them.

Everything else is upstream tree-sitter-lua, unchanged.

## References

- [Lua Documentation](https://www.lua.org/docs.html)

## Acknowledgement

The [external scanner](/src/scanner.c) was initially based on these repositories:

- [Azganoth/tree-sitter-lua](https://github.com/Azganoth/tree-sitter-lua)
- [euclidianAce/tree-sitter-teal](https://github.com/euclidianAce/tree-sitter-teal)
