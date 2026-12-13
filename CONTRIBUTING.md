# Contributing

Thank you for reading this far.

## Issues

Issues are the best way to help: a bug, a build that fails on your machine,
a tool whose answer surprised your agent, a question about how something
works. Please say what you ran, on which system, and what came back
(`./build/cutmachine --version` and `--check-setup` help).

For a security issue, use GitHub's private vulnerability reporting (the
Security tab, then "Report a vulnerability") rather than a public issue.

## Pull requests

This repository is published from the author's working copy, one update at
a time, and its history only moves forward with those updates. A pull
request therefore cannot be merged as it is. It is still read: when a
change is accepted, it is made in the working copy, with your pull request
as its source, and arrives here with the next update, whose description
credits it.

A pull request has the best chance when it is small, fixes one thing, and
comes with a test or a way to see the problem. Before a large change, an
issue to discuss it saves both of us time.

## The code

- C++17, Google style with four-space indentation and 80 columns
  (`.clang-format`); comments in English.
- The engine comes first: a capability exists in the engine, then in the
  command line, then in the MCP server, then in the window.
- `ctest --test-dir build --output-on-failure` runs the suite. The
  continuous integration builds and tests the Linux build without a
  window, checks the format and scans for secrets.

By contributing, you agree that your contribution is licensed under the
GNU Affero General Public License, version 3 or any later version, like the
rest of the project.
