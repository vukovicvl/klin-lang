# Klin for VS Code

This local extension associates `.kln` files with Klin. It contributes a
TextMate grammar, comment toggling, matching brackets and quote pairs.
It runs without a language server or a build step.

From the root of the source tree, open a temporary extension development window.

```sh
code --extensionDevelopmentPath="$PWD/editors/vscode" examples/dot_product.kln
```

To keep the extension available on Linux, link the directory into your local
extensions folder and reload VS Code. Keep the source directory in place.

```sh
mkdir -p "$HOME/.vscode/extensions"
ln -sT "$PWD/editors/vscode" "$HOME/.vscode/extensions/klin-language"
```

Check that the language indicator reads **Klin** when you open a `.kln` file.
Compiler diagnostics remain available from `klinc` in the terminal.
