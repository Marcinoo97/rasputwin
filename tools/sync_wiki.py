#!/usr/bin/env python3
"""
RasPutWin — GitHub Wiki Generator & Link/Asset Rewriter
SPDX-License-Identifier: BSD-2-Clause-Patent

Transforms README.md (into Home.md) and all docs/*.md files into a self-contained
GitHub Wiki directory tree complete with _Sidebar.md, _Footer.md, and assets/:
  - Rewrites cross-doc relative links (including #anchors) to canonical GitHub Wiki URLs.
  - Copies docs/assets/ into wiki/assets/ and rewrites image URLs to raw Wiki asset URLs.
  - Rewrites relative links to non-wiki repository files/directories (LICENSE, drivers/,
    tools/, firmware/, etc.) to https://github.com/<repo>/{blob,tree}/<branch>/<path>.
  - Strips duplicate top-level H1 headings on subpages (GitHub Wiki renders the page
    name as the top H1 automatically).
  - Validates that every internal Wiki page target, #anchor, and asset exists.
"""

from __future__ import annotations

import argparse
import os
import re
import shutil
import sys
from pathlib import Path

CANONICAL_WIKI_SLUGS: dict[str, tuple[str, str]] = {
    "README.md": ("Home", "Overview"),
    "docs/INSTALL_GUIDE.md": ("Installation-and-Setup-Guide", "Installation & Setup Guide"),
    "docs/SHOWCASE.md": ("Image-Showcase", "Image Showcase"),
    "docs/BENCHMARKS.md": ("Performance-Benchmarks", "Performance Benchmarks"),
    "docs/BENCHMARKS_DETAILED.md": ("Detailed-Benchmarks", "Detailed Benchmarks"),
    "docs/DUAL_BOOT_GUIDE.md": ("Dual-Boot-Guide", "Dual-Boot Guide"),
    "docs/FAQ.md": ("FAQ", "FAQ"),
    "docs/DEVELOPMENT.md": ("Developer-and-Build-Guide", "Developer & Build Guide"),
}


def heading_slug(heading_text: str) -> str:
    s = re.sub(r"\[([^\]]+)\]\([^)]+\)", r"\1", heading_text)
    s = re.sub(r"[`*~]", "", s).strip().lower()
    s = re.sub(r"[^\w\s_-]", "", s)
    return re.sub(r"\s", "-", s)


def derive_wiki_slug_and_title(rel_path: str, text: str) -> tuple[str, str]:
    if rel_path in CANONICAL_WIKI_SLUGS:
        return CANONICAL_WIKI_SLUGS[rel_path]
    m = re.search(r"^#\s+(.+)$", text, flags=re.M)
    title = m.group(1).strip() if m else Path(rel_path).stem.replace("_", " ").title()
    clean_title = re.sub(r"[`*~]", "", title)
    slug = re.sub(r"[^A-Za-z0-9]+", "-", clean_title.replace("&", "and")).strip("-")
    return slug, clean_title


def discover_wiki_pages(repo_root: Path) -> dict[str, tuple[str, str]]:
    pages: dict[str, tuple[str, str]] = {}
    readme = repo_root / "README.md"
    if not readme.is_file():
        raise FileNotFoundError(f"Missing {readme}")
    pages["README.md"] = derive_wiki_slug_and_title("README.md", readme.read_text(encoding="utf-8"))

    docs_dir = repo_root / "docs"
    ordered_known = [k for k in CANONICAL_WIKI_SLUGS if k != "README.md"]
    for rel in ordered_known:
        p = repo_root / rel
        if p.is_file():
            pages[rel] = derive_wiki_pages_entry(rel, p)

    for p in sorted(docs_dir.glob("*.md")):
        rel = p.relative_to(repo_root).as_posix()
        if rel not in pages:
            pages[rel] = derive_wiki_pages_entry(rel, p)

    return pages


def derive_wiki_pages_entry(rel: str, path: Path) -> tuple[str, str]:
    return derive_wiki_slug_and_title(rel, path.read_text(encoding="utf-8"))


def strip_leading_h1(md_text: str) -> str:
    lines = md_text.splitlines()
    for idx, line in enumerate(lines):
        if line.strip() == "":
            continue
        if re.match(r"^#\s+", line):
            del lines[idx]
            while idx < len(lines) and lines[idx].strip() == "":
                del lines[idx]
        break
    return "\n".join(lines) + "\n"


def inject_visible_wiki_heading_anchors(md_text: str, repo_slug: str) -> str:
    """
    GitHub's Wiki HTML sanitizer only preserves `id` on `<a>` elements (prefixing with
    `user-content-`), while GitHub Wiki's CSS hides `.markdown-heading a.anchor` (`display: none`)
    and empty `<a></a>` elements have a 0x0 layout box ignored by `scrollIntoView()`.
    Injecting `<a id="toc-<slug>"><img src=".../px.svg" width="1" height="1" alt=""></a>`
    provides a real 1x1 layout box at the heading's exact coordinates with zero underline,
    so `#toc-<slug>` triggers GitHub's `core.js` scroller cleanly.
    """
    px_url = f"https://raw.githubusercontent.com/wiki/{repo_slug}/assets/px.svg"
    segments = re.split(r"(```.*?```)", md_text, flags=re.S)
    out: list[str] = []
    seen_counts: dict[str, int] = {}

    for i, seg in enumerate(segments):
        if i % 2 == 1:
            out.append(seg)
            continue

        new_lines: list[str] = []
        for line in seg.splitlines():
            m = re.match(r"^(#{2,6})\s+(.*)$", line)
            if m:
                hashes, heading_body = m.group(1), m.group(2)
                base_slug = heading_slug(heading_body)
                cnt = seen_counts.get(base_slug, 0)
                seen_counts[base_slug] = cnt + 1
                slug = base_slug if cnt == 0 else f"{base_slug}-{cnt}"
                new_lines.append(
                    f'{hashes} <a id="toc-{slug}"><img src="{px_url}" width="1" height="1" alt=""></a>{heading_body}'
                )
            else:
                new_lines.append(line)
        out.append("\n".join(new_lines))

    res = "".join(out)
    if not res.endswith("\n"):
        res += "\n"
    return res


def wiki_fragment(frag: str | None) -> str:
    if not frag:
        return ""
    clean = frag
    for prefix in ("user-content-toc-", "user-content-", "toc-"):
        if clean.startswith(prefix):
            clean = clean[len(prefix) :]
            break
    return f"#toc-{clean}"


def rewrite_markdown(
    md_text: str,
    src_rel: str,
    repo_root: Path,
    pages: dict[str, tuple[str, str]],
    repo_slug: str,
    branch: str,
    local_Verify_collector: list[tuple[str, str, str | None]],
) -> str:
    src_dir = (repo_root / src_rel).parent
    wiki_base = f"https://github.com/{repo_slug}/wiki"
    raw_wiki_base = f"https://raw.githubusercontent.com/wiki/{repo_slug}"
    blob_base = f"https://github.com/{repo_slug}/blob/{branch}"
    tree_base = f"https://github.com/{repo_slug}/tree/{branch}"

    def resolve_target(raw_url: str, is_image: bool) -> str:
        url = raw_url.strip()
        if url.startswith(("http://", "https://", "mailto:")):
            return url

        if "#" in url:
            rel_part, frag = url.split("#", 1)
        else:
            rel_part, frag = url, None

        if rel_part == "":
            cur_slug = pages[src_rel][0]
            norm_frag = frag[len("user-content-") :] if (frag and frag.startswith("user-content-")) else frag
            local_Verify_collector.append((src_rel, cur_slug, norm_frag))
            return wiki_fragment(norm_frag) if norm_frag else url

        target_abs = Path(os.path.normpath(src_dir / rel_part))
        try:
            target_rel = target_abs.relative_to(repo_root).as_posix()
        except ValueError:
            raise ValueError(f"Link escapes repository root in {src_rel}: {raw_url}")

        # 1. Image or static asset inside docs/assets/
        if target_rel.startswith("docs/assets/"):
            asset_sub = target_rel[len("docs/") :]
            if not (repo_root / target_rel).is_file():
                raise FileNotFoundError(f"Missing asset referenced in {src_rel}: {target_rel}")
            return f"{raw_wiki_base}/{asset_sub}"

        if is_image:
            if not (repo_root / target_rel).is_file():
                raise FileNotFoundError(f"Missing image referenced in {src_rel}: {target_rel}")
            return f"https://raw.githubusercontent.com/{repo_slug}/{branch}/{target_rel}"

        # 2. Mapped Wiki page (README.md or docs/*.md)
        if target_rel in pages:
            wiki_slug = pages[target_rel][0]
            norm_frag = frag[len("user-content-") :] if (frag and frag.startswith("user-content-")) else frag
            local_Verify_collector.append((src_rel, wiki_slug, norm_frag))
            page_url = wiki_base if wiki_slug == "Home" else f"{wiki_base}/{wiki_slug}"
            return f"{page_url}{wiki_fragment(norm_frag)}" if norm_frag else page_url

        # 3. Other repository directory or file -> link to GitHub tree/blob on branch
        full_target = repo_root / target_rel
        if not full_target.exists():
            raise FileNotFoundError(f"Broken repo path in {src_rel}: {raw_url} -> {target_rel}")

        suffix = f"#{frag}" if frag else ""
        if full_target.is_dir():
            return f"{tree_base}/{target_rel}{suffix}"
        return f"{blob_base}/{target_rel}{suffix}"

    # Split out fenced code blocks so code examples are never modified
    segments = re.split(r"(```.*?```)", md_text, flags=re.S)
    out_segments: list[str] = []

    linked_img_re = re.compile(r"\[!\[([^\]]*)\]\(([^)]+)\)\]\(([^)]+)\)")
    img_re = re.compile(r"!\[([^\]]*)\]\(([^)]+)\)")
    link_re = re.compile(r"(?<!!)\[([^\[\]]+)\]\(([^)]+)\)")

    for i, seg in enumerate(segments):
        if i % 2 == 1:
            out_segments.append(seg)
            continue

        # Pass 1: [![alt](img-url)](link-url) — stash placeholders so Pass 2/3 don't re-touch
        placeholders: list[str] = []

        def repl_linked_img(m: re.Match[str]) -> str:
            alt, img_u, link_u = m.group(1), m.group(2), m.group(3)
            new_img = resolve_target(img_u, is_image=True)
            new_lnk = resolve_target(link_u, is_image=False)
            token = f"@@WIKI_LINKED_IMG_{len(placeholders)}@@"
            placeholders.append(f"[![{alt}]({new_img})]({new_lnk})")
            return token

        seg = linked_img_re.sub(repl_linked_img, seg)

        # Pass 2: Standalone ![alt](img-url)
        def repl_img(m: re.Match[str]) -> str:
            alt, img_u = m.group(1), m.group(2)
            new_img = resolve_target(img_u, is_image=True)
            token = f"@@WIKI_LINKED_IMG_{len(placeholders)}@@"
            placeholders.append(f"![{alt}]({new_img})")
            return token

        seg = img_re.sub(repl_img, seg)

        # Pass 3: Standalone [label](link-url)
        def repl_link(m: re.Match[str]) -> str:
            label, link_u = m.group(1), m.group(2)
            new_lnk = resolve_target(link_u, is_image=False)
            return f"[{label}]({new_lnk})"

        seg = link_re.sub(repl_link, seg)

        for idx, val in enumerate(placeholders):
            seg = seg.replace(f"@@WIKI_LINKED_IMG_{idx}@@", val)

        out_segments.append(seg)

    return "".join(out_segments)


def build_sidebar(pages: dict[str, tuple[str, str]], repo_slug: str, branch: str) -> str:
    wiki_base = f"https://github.com/{repo_slug}/wiki"
    lines = [
        "### RasPutWin Wiki",
        "",
    ]
    icons = {
        "Home": "🏠",
        "Installation-and-Setup-Guide": "📖",
        "Image-Showcase": "🖼️",
        "Performance-Benchmarks": "📊",
        "Detailed-Benchmarks": "🔬",
        "Dual-Boot-Guide": "🔀",
        "FAQ": "❓",
        "Developer-and-Build-Guide": "🛠️",
    }
    for _, (slug, title) in pages.items():
        icon = icons.get(slug, "📄")
        url = wiki_base if slug == "Home" else f"{wiki_base}/{slug}"
        lines.append(f"- {icon} **[{title}]({url})**")

    lines.extend(
        [
            "",
            "---",
            "",
            "### Project Links",
            "",
            f"- 📦 **[GitHub Releases](https://github.com/{repo_slug}/releases)**",
            f"- ⚙️ **[CI Workflows](https://github.com/{repo_slug}/actions)**",
            f"- ⚖️ **[License](https://github.com/{repo_slug}/blob/{branch}/LICENSE)**",
            "",
        ]
    )
    return "\n".join(lines)


def build_footer(repo_slug: str, branch: str) -> str:
    return (
        f"*Synced automatically from [`{repo_slug}`](https://github.com/{repo_slug}/tree/{branch}) "
        f"(`README.md` & `docs/`). Edit documentation in the main repository.*\n"
    )


def generate_wiki(repo_root: Path, out_dir: Path, repo_slug: str, branch: str) -> None:
    pages = discover_wiki_pages(repo_root)
    if out_dir.exists():
        shutil.rmtree(out_dir)
    out_dir.mkdir(parents=True, exist_ok=True)

    # Copy docs/assets -> out_dir/assets
    src_assets = repo_root / "docs" / "assets"
    if src_assets.is_dir():
        shutil.copytree(src_assets, out_dir / "assets")

    verify_targets: list[tuple[str, str, str | None]] = []
    wiki_anchors: dict[str, set[str]] = {}

    for src_rel, (wiki_slug, _) in pages.items():
        raw_md = (repo_root / src_rel).read_text(encoding="utf-8")
        if wiki_slug != "Home":
            raw_md = strip_leading_h1(raw_md)

        converted = rewrite_markdown(
            raw_md,
            src_rel=src_rel,
            repo_root=repo_root,
            pages=pages,
            repo_slug=repo_slug,
            branch=branch,
            local_Verify_collector=verify_targets,
        )
        # Collect anchors present in the converted Markdown before injecting HTML <a> tags
        no_code = re.sub(r"```.*?```", "", converted, flags=re.S)
        wiki_anchors[wiki_slug] = {
            heading_slug(m.group(1))
            for line in no_code.splitlines()
            if (m := re.match(r"^#{1,6}\s+(.*)$", line))
        }

        converted = inject_visible_wiki_heading_anchors(converted, repo_slug)
        out_file = out_dir / f"{wiki_slug}.md"
        out_file.write_text(converted, encoding="utf-8")

    (out_dir / "_Sidebar.md").write_text(build_sidebar(pages, repo_slug, branch), encoding="utf-8")
    (out_dir / "_Footer.md").write_text(build_footer(repo_slug, branch), encoding="utf-8")

    # Validate every cross-wiki page & heading anchor reference
    errors = 0
    for src_rel, target_slug, frag in verify_targets:
        if target_slug not in wiki_anchors:
            print(f"ERROR: {src_rel} links to unknown Wiki page '{target_slug}'", file=sys.stderr)
            errors += 1
        elif frag and frag not in wiki_anchors[target_slug]:
            print(
                f"ERROR: {src_rel} links to missing anchor '{target_slug}#{frag}' "
                f"(available: {sorted(wiki_anchors[target_slug])})",
                file=sys.stderr,
            )
            errors += 1

    if errors:
        raise RuntimeError(f"Wiki validation failed with {errors} broken anchor/page reference(s).")

    print(
        f"Generated {len(pages)} Wiki pages + _Sidebar.md + _Footer.md + assets/ in {out_dir} "
        f"({len(verify_targets)} internal Wiki links/anchors verified, 0 errors)."
    )
    for src_rel, (slug, title) in pages.items():
        print(f"  {src_rel:28s} -> {slug}.md ({title})")


def main() -> None:
    parser = argparse.ArgumentParser(description="Build and validate GitHub Wiki tree from README.md and docs/.")
    parser.add_argument("--repo-root", default=".", help="Path to main repository root")
    parser.add_argument("--out-dir", required=True, help="Output directory for generated Wiki repository contents")
    parser.add_argument("--repo", default="jay0lee/RasPutWin", help="GitHub owner/repo slug")
    parser.add_argument("--branch", default="main", help="Default branch name for source blob/tree links")
    args = parser.parse_args()

    generate_wiki(
        repo_root=Path(args.repo_root).resolve(),
        out_dir=Path(args.out_dir).resolve(),
        repo_slug=args.repo,
        branch=args.branch,
    )


if __name__ == "__main__":
    main()
