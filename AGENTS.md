# Regras do Workspace — IV-COOP

Este repositório implementa o **IV-COOP**, mod cooperativo open-source (2–4 jogadores) para **Grand Theft Auto IV: The Complete Edition** (alvo principal: **v1.2.0.59**, 32-bit x86), cobrindo **GTA IV Base**, **TLAD** e **TBoGT**, com paridade de funcionalidades com o `Karimov-Akbar/sa-coop`.

## Arquitetura (Feature-Sliced Design)
- Direção estrita de dependências: `common` ← `net` / `game` ← `features` ← `ui` ← `client` / `server`.
- Slices em `src/features/*` são isolados e **não** devem importar internals uns dos outros; comunique-se via interfaces em `src/common/` ou barramento de eventos.
- Toda adição ou refatoração estrutural deve respeitar `tools/fsd_check.py`.

## Regras Críticas de Engenharia (GTA IV / RAGE)
1. **x86 32-bit obrigatório:** O executável do GTA IV é 32-bit. Todo build CMake/MSVC e dependência deve compilar para `Win32` (`x86`), C++20.
2. **Compatibilidade FusionFix & Instalador:** O mod deve ser distribuído como `plugins/ivcoop.asi` (Ultimate ASI Loader). **Nunca** sobrescreva `dinput8.dll` no runtime do mod; dependências de terceiros (**FusionFix**, **Ultimate ASI Loader**, **VC++ x86**) são baixadas pelo instalador (`src/installer/`) a partir de releases oficiais com verificação SHA-256 (sem commitar binários de terceiros no repo).
3. **Sem offsets soltos:** Endereços e assinaturas de memória existem **exclusivamente** em `src/game/signatures/` usando pattern scanning validado.
4. **Thread safety:** Nativas RAGE e APIs D3D9/ImGui só podem rodar em suas threads principais (tick do jogo e render). Threads de rede/áudio comunicam-se via filas thread-safe.
5. **Segurança de Episódio (`EpisodeGuard`):** Sempre verifique `GET_CURRENT_EPISODE` (`0` = IV, `1` = TLAD, `2` = TBoGT) e o manifest em `data/episodes/` antes de requisitar streaming de modelos, armas, veículos ou animações.
6. **Proteção de Saves:** O mod nunca deve gravar progresso co-op por cima do save single-player sem backup automático prévio.
7. **Sem loops de rede:** Eventos recebidos da rede (dano, troca de rádio, buzina, skip) não devem reemitir o mesmo evento de volta.
8. **Internacionalização:** Nenhum texto visível ao usuário deve ficar hardcoded na UI; adicione sempre chaves em `data/locales/pt-BR.json` e `data/locales/en-US.json`.

## Registro de Handoff (OBRIGATÓRIO para qualquer agente de IA)
- **Antes de começar qualquer tarefa**, leia `HANDOFF.md` na raiz: ele diz o que já foi feito, qual foi o último passo da IA anterior, o que está publicado no feed do launcher e o que está pendente.
- **Ao terminar cada tarefa** (inclusive tarefas pequenas, parciais ou que falharam), atualize `HANDOFF.md` antes de encerrar a resposta: reescreva "Último passo", adicione uma linha no topo do "Histórico" e ajuste "Estado atual", "Próximos passos" e "Pendências conhecidas" quando mudarem.
- Registre o que foi **verificado** (build, testes, teste no jogo, revisão publicada) e o que **não** foi.
- Nunca grave senhas, chaves privadas, tokens ou dados pessoais em `HANDOFF.md`; cite apenas o caminho onde ficam.

## Coordenação de Agentes
- Antes de iniciar mudanças grandes, leia `HANDOFF.md`, `MASTER_PROMPT.md`, `docs/FEATURE_PARITY_MATRIX.md` e os papéis em `agents/`.
- Respeite a propriedade de diretórios de cada agente (evite que dois subagentes editem os mesmos arquivos simultaneamente).
