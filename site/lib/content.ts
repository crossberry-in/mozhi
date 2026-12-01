export const productStatus = "Proprietary Software – All Rights Reserved.";
export const copyright = "© 2026 Mozhi. All Rights Reserved.";
export const examples = [
  {
    id: "hello",
    label: "Hello, Mozhi",
    file: "hello.mz",
    description: "A familiar first line. A new place to start.",
    code: '# Your first Mozhi program\necho("Hello, world!")\n\nlet language = "Mozhi"\necho(language)',
    output: "Hello, world!\nMozhi",
    note: "Strings, mutable variables and one-argument output calls in the native scalar profile.",
  },
  {
    id: "functions",
    label: "Make it reusable",
    file: "functions.mz",
    description: "Small functions. Clear intent. Less ceremony.",
    code: "# A little function goes a long way\nfn add(a, b) {\n    return a + b\n}\n\nlet answer = add(20, 22)\necho(answer)",
    output: "42",
    note: "The native scalar profile supports numeric parameters and explicit return values.",
  },
  {
    id: "loops",
    label: "Find your rhythm",
    file: "count.mz",
    description: "Readable control flow that gets out of your way.",
    code: "# One step at a time\nlet count = 1\nwhile (count <= 3) {\n    echo(count)\n    count += 1\n}",
    output: "1\n2\n3",
    note: "Mutable scalars and bounded execution through the native runtime’s existing fuel limits.",
  },
] as const;

export const docEntries = [
  {
    title: "Install Mozhi",
    description:
      "Verified Linux and Android Linux installation, update and uninstall.",
    href: "/install/",
    category: "Start here",
  },
  {
    title: "Quick start",
    description: "Install the published CLI and run your first program.",
    href: "/docs/#quick-start",
    category: "Start here",
  },
  {
    title: "Language basics",
    description: "Variables, functions and control flow.",
    href: "/docs/#language",
    category: "The language",
  },
  {
    title: "MZX packages",
    description: "Build, inspect and verify package 2.0 artifacts.",
    href: "/docs/#packages",
    category: "Build & run",
  },
  {
    title: "Standalone executables",
    description: "Create a target-specific host Linux executable.",
    href: "/docs/#standalone",
    category: "Build & run",
  },
  {
    title: "Terminal input",
    description: "Pipes, heredocs and stdin without temporary source files.",
    href: "/docs/#stdin",
    category: "Build & run",
  },
  {
    title: "Choose your CLI",
    description: "Understand native 3.12, native 3.11 and npm 3.10.",
    href: "/docs/#profiles",
    category: "Start here",
  },
  {
    title: "Example explorer",
    description: "Read scalar examples and their reference output.",
    href: "/playground/",
    category: "Learn by doing",
  },
  {
    title: "Release status",
    description: "What is published, and what is still in development.",
    href: "/releases/",
    category: "Project",
  },
  {
    title: "Roadmap",
    description: "The path toward the Universal Build System.",
    href: "/roadmap/",
    category: "Project",
  },
  {
    title: "Software terms",
    description: "Proprietary closed-source software and distribution terms.",
    href: "/legal/",
    category: "Project",
  },
];
