package main

import (
        "fmt"
        "os"

        "github.com/crossberry-in/mozhi/cmd/mozhi-tui/internal/commands"
)

func main() {
        if len(os.Args) < 2 {
                commands.ShowHelp()
                return
        }

        cmd := os.Args[1]
        args := os.Args[2:]

        switch cmd {
        case "build", "b":
                commands.Build(args)
        case "run", "r":
                commands.Run(args)
        case "test", "t":
                commands.Test(args)
        case "fmt", "f":
                commands.Format(args)
        case "lint", "l":
                commands.Lint(args)
        case "doc", "d":
                commands.Doc(args)
        case "new", "n":
                commands.New(args)
        case "init", "i":
                commands.Init(args)
        case "add", "a":
                commands.Add(args)
        case "remove", "rm":
                commands.Remove(args)
        case "update", "u":
                commands.Update(args)
        case "clean", "c":
                commands.Clean(args)
        case "repl":
                commands.REPL(args)
        case "bg":
                commands.ShowBG(args)
        case "version", "v", "--version", "-v":
                commands.Version()
        case "help", "h", "--help", "-h":
                commands.ShowHelp()
        default:
                fmt.Fprintf(os.Stderr, "Unknown command: %s\n", cmd)
                commands.ShowHelp()
                os.Exit(1)
        }
}
