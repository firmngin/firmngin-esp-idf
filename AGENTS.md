# AGENTS — Firmngin ESP-IDF Component

## Sub-Agent Delegation (mandatory)

- **Always spawn a sub-agent** for every task; the main agent is the orchestrator and reviewer.
- The main agent always **validates the sub-agent's result against the goal** before calling the task done.
