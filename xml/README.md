# XML

Wrappers for the [quick-xml](https://crates.io/crates/quick-xml) and
[xmltree-ns](https://crates.io/crates/xmltree-ns) crates.

## Parsing Strictness: xmltree vs libxml2

`xmltree` is fundamentally stricter than `libxml2` when it comes to XML
specification validity, particularly regarding namespaces and qualified names.
While `libxml2` permissively parses malformed namespaces without throwing an
error (default behavior), `xmltree` strictly rejects them.

Concrete examples of `xmltree` enforcing stricter validity include:

1.  **Unbound Namespace Prefixes**

    -   **Example:** `<foo:bar/>` *(where `xmlns:foo` is not defined)*
    -   **libxml2:** Parses successfully.
    -   **xmltree:** Returns error (`prefix is unbound`).

2.  **Invalid Qualified Names**

    -   **Example:** `<:foo/>` *(empty prefix)*
    -   **libxml2:** Parses successfully.
    -   **xmltree:** Returns error (`Qualified name is invalid:`).

3.  **Unexpected Tokens inside Qualified Names**

    -   **Example:** `<a:b:c/>` *(multiple colons)*
    -   **libxml2:** Parses successfully.
    -   **xmltree:** Returns error (`Unexpected token inside qualified name:`).

4.  **DTD `<!ENTITY>` Declarations**

    -   **Example:** `<!DOCTYPE r [<!ENTITY e "x">]><r>&e;</r>`
    -   **libxml2:** Parses entity declarations.
    -   **xmltree:** Returns error (`XML entity declarations are not allowed`)
        to prevent unbounded entity expansion. Predefined XML entities (`&lt;`,
        `&gt;`, `&amp;`, `&apos;`, `&quot;`), numeric character references
        (`&#...;`, `&#x...;`), and entity-free `<!DOCTYPE>` declarations remain
        supported.

Consumers migrating from `libxml2` to `xmltree` might implicitly depend on this
"lax" behavior (Hyrum's Law). When migrating existing consumers, ensure their
workloads do not rely on `libxml2`'s permissive parsing of these malformed
namespace patterns or custom DTD entity declarations.
