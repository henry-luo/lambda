"""Build the opt-in Lambda formatter with the control's unchanged AST printer."""

from pathlib import Path
from string import Template

HERE = Path(__file__).resolve().parent
CONTROL = HERE / "prettier_ast2.ls"


def optimized_source(control=CONTROL):
    source = control.read_text()

    def section(first, after=None):
        start = source.index("\n" + first) + 1
        end = source.index("\n" + after, start) if after else len(source)
        return source[start:end].rstrip()

    template = Template((HERE / "prettier_ast_optimized.ls.in").read_text())
    return template.substitute(
        kinds=section("let DOC_TEXT", "type Doc"),
        settings=section("let ast_path", "fn doc_leaf"),
        indent=section("fn indent_string", "fn render_result"),
        literals=section("fn json_quote", "fn print_nodes_at"),
        printer=section("fn node_key"),
    )


if __name__ == "__main__":
    output = HERE.parents[2] / "temp/prettier_ast_optimized.ls"
    output.parent.mkdir(exist_ok=True)
    output.write_text(optimized_source())
    for suffix in (".txt", ".formatted.txt"):
        output.with_suffix(suffix).write_bytes(CONTROL.with_suffix(suffix).read_bytes())
    print(output)
