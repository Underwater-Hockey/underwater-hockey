# Security policy

## Reporting a problem

Please report security problems privately, not in a public issue or pull request.

Use GitHub's private vulnerability reporting: on the repository page, open **Security**, then
**Report a vulnerability**. Only the maintainers can see the report.

Report it this way if you find:

- a secret in the repository or its history (a password, key, token, keystore or provisioning
  profile);
- a way for the game, its editor tooling or its build scripts to run code, read files or open
  network access it should not;
- personal data that should not be public.

You will get an answer within 7 days. Please give us a reasonable time to fix it before you talk
about it in public.

## Scope notes

- The editor tooling in `Content/Python/` (`claude_dev_tools.py`) and the Unreal MCP plugin let a
  local agent run Python inside the editor through `http://127.0.0.1:8000/mcp`. That endpoint is
  meant for the local machine only. A way to reach it from another machine is in scope.
- Problems in Unreal Engine itself go to Epic Games, not here.
