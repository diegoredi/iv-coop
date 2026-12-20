---
name: gtaiv-coop-dev
description: >-
  Runbook for developing, orchestrating agents, validating Feature-Sliced Design
  rules, and checking GTA IV/EFLC episode safety in the IV-COOP mod repository.
  Use when planning phases, implementing features, adding network packets,
  touching RAGE hooks, or preparing releases for IV-COOP.
---

# IV-COOP Development Workflow

Siga este procedimento ao executar qualquer fase ou feature do projeto **IV-COOP**.

## 1. Preparação
0. Leia `HANDOFF.md` (o que já foi feito, último passo da IA anterior, pendências).
1. Leia `AGENTS.md` e verifique a fase correspondente em `MASTER_PROMPT.md`.
2. Confirme em `docs/FEATURE_PARITY_MATRIX.md` quais requisitos de `sa-coop` e de `IV / TLAD / TBoGT` estão no escopo da tarefa.
3. Defina/congele contratos em `src/common/` antes de dividir trabalho entre múltiplos subagentes.

## 2. Delegação aos Especialistas
Consulte `agents/antigravity_definitions.json` e os prompts completos em `agents/`:
- `lead-architect` (`agents/01-lead-architect.md`) — contratos, FSD e revisão.
- `rage-reverse-engineer` (`agents/02-rage-reverse-engineer.md`) — `src/game/`, `src/client/`, `data/episodes/`.
- `networking-engineer` (`agents/03-networking-engineer.md`) — `src/common/protocol/`, `src/net/`, `src/server/`, `src/features/session/`.
- `world-physics-sync` (`agents/04-world-physics-sync.md`) — `player_sync`, `vehicle_sync`, `world_sync`.
- `story-dlc-engineer` (`agents/05-story-dlc-engineer.md`) — `mission_sync`, `cutscene_sync`, `activities`, `data/cutscenes/`, `tools/sco_analyzer/`.
- `ui-social-audio` (`agents/06-ui-social-audio.md`) — `src/ui/`, `skins`, `animations`, `comms`, `data/locales/`.
- `qa-tooling-engineer` (`agents/07-qa-tooling-engineer.md`) — `tests/`, `tools/`, `CMakeLists.txt`.
- `installer-devops-engineer` (`agents/08-installer-devops-engineer.md`) — `src/installer/`, `data/installer/`.

## 3. Checklist de Validação antes de Concluir
- [ ] Dependências respeitam a camada FSD (`tools/fsd_check.py`, quando disponível).
- [ ] Zero offsets hardcoded fora de `src/game/signatures/`.
- [ ] Todos os assets/armas/veículos/animações passam pelo `EpisodeGuard` (`0` = IV, `1` = TLAD, `2` = TBoGT).
- [ ] Novas mensagens de rede possuem serialização/deserialização segura e teste round-trip.
- [ ] Nenhuma chamada RAGE/D3D9 é feita a partir de threads de rede ou áudio.
- [ ] Strings de UI adicionadas em `data/locales/pt-BR.json` e `data/locales/en-US.json`.
- [ ] Build `Win32` (`x86`) e testes unitários executados sem erros (ou documentado explicitamente o que falta para compilar localmente).
- [ ] `HANDOFF.md` atualizado ("Último passo" + nova linha no topo do "Histórico" + estado/pendências).
