# Shaderixel assistant guide

Inspect the active document with `document.info` before editing. Search the API
with `cy_tools_search`, load only the needed schemas with `cy_tools_describe`,
then use `cy_tools_call`. `view: "categories"` returns domain names and function
counts. Use `category: "layer"` or `category: "paint3d"` to restrict the search.
All original `shaderixel.*` names remain available as compatibility names, with
the same arguments, results and permissions. Plugin prefixes remain unchanged.

List effects before adding a filter. Controlled profiles apply the Assistant
panel's write and file permissions to every call, including calls inside scripts.
Validate errors before continuing. Save explicitly: editing never saves a file
automatically. `document.save` needs an absolute path and `overwrite: true` to
replace a file. An interrupted or failed chain does not roll back completed edits.
Never replay a mutation to recover a missing result.

`cy_tools_call` accepts `grep: {text, ignore_case, limit, context_lines}`. The SDK
executes the command once, retains its complete result and returns filtered lines.
Continue with `cy_resources_grep` using `resource.uri`, `nextCursor` and exactly
the same search options. A retained resource belongs to its caller, expires and
has bounded storage. This grep does not run an external program.

When enabled, `cy_tools_execute` accepts an async JavaScript function body:

```js
const doc = await tools.call('document.info', {});
const effects = await tools.call('effect.list', {limit: 3});
return {width: doc.width, height: doc.height, effects: effects.effects};
```

Only the returned value and completed call count reach the agent. The application
embeds the interpreter; there is no Node.js, shell, file, network or environment
API in the VM. Tools retain their application permissions and cancellation.
Without Code Mode, call each API through `cy_tools_call`.

`render.image` and `ui.capture` return private PNG resources. Follow the manifest's
`firstUri` and each chunk's `nextUri` through `cy_resources_read`. A preview is
not the complete image. Use `ShaderixelCli download URI output.png` when needed.

When the optional documentation index is enabled, search
`cy_tools_search({view: "documentation"})`. The CyDoc link opens the complete
offline human manual. Read the English or French Markdown manual through its
registered resource URI. `readable: false` means the link needs a suitable client
reader; the index does not download it. Custom links never grant filesystem or
network access. `shaderixel://documentation/integration` contains the separate
documentation integration notes for coding assistants.
