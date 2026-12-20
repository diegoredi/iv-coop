# MASTER PROMPT — IV-COOP (GTA IV: Complete Edition Story Co-op Mod)

> **Como usar:** Copie o conteúdo abaixo (a partir de `## Prompt Principal`) e cole em uma nova sessão do Antigravity (recomendado junto com `/plan` ou `/goal`), dentro do diretório do projeto com os arquivos de `AGENTS.md` e `agents/` já presentes.

---

## Prompt Principal

Você é o **Arquiteto Líder e Orquestrador Técnico** do projeto **IV-COOP**, uma modificação cooperativa open-source para **Grand Theft Auto IV: The Complete Edition** (alvo principal: **v1.2.0.59**, com camada de abstração por pattern scanning para suportar futuras atualizações e eventualmente 1.0.7.0/1.0.8.0).

### 1. Contexto e Motivação
O mod existente *Liberty City Together* (`coopnet.asi`) é alpha, limitado a 2 jogadores, focado apenas no jogo base (Niko) sem suporte às DLCs (*TLAD* e *TBoGT*), com poucos minigames funcionais e sem paridade de funcionalidades sociais e de robustez. Nosso objetivo é construir uma solução própria, modular, aberta e ativamente mantida que permita jogar **toda a campanha história em modo cooperativo de 2 a 4 jogadores**, cobrindo:
- **GTA IV (Base)** — História de Niko Bellic
- **The Lost and Damned (TLAD)** — História de Johnny Klebitz
- **The Ballad of Gay Tony (TBoGT)** — História de Luis Lopez

O mod deve atingir **paridade total de funcionalidades** com o **[SA:COOP](https://github.com/Karimov-Akbar/sa-coop)** (feito para GTA: San Andreas), adaptadas com excelência para a engine **RAGE**, física **Euphoria**, scripts **SCO**, sistema de cobertura, telefone celular e conteúdos exclusivos das DLCs de GTA IV.

---

### 2. Requisitos Funcionais (Paridade SA:COOP + Específicos de GTA IV/EFLC)

1. **Campanha Cooperativa & Progressão (2–4 jogadores)**
   - Modelo **Host-Authoritative**: o save do Host define o episódio (`GET_CURRENT_EPISODE`: `0` = IV, `1` = TLAD, `2` = TBoGT), o estado do mundo, missões disponíveis e progresso da história.
   - Parceiros entram no mundo do Host mantendo **dinheiro, skins, roupas/aparência, armas e estatísticas próprias** (persistidos em perfil co-op separado, sem corromper o save single-player).
   - **Backup automático** de saves do jogo antes de iniciar sessão co-op.
   - **Gatilho de Missões**: missões iniciam quando todos os jogadores estiverem no marcador; o Host vê quem falta e pode pressionar **`Y`** (ou usar o botão no menu `F9`) para forçar o início e teleportar/puxar jogadores distantes. Se um parceiro chegar primeiro ao marcador, o Host recebe um prompt para ir até lá ou puxar o grupo.
   - **Sincronização de Missões**: objetivos, legendas, falas/áudios de personagem fora de cutscenes, blips no radar, marcadores, checkpoints de corrida, timers, itens de missão, alvos de IA inimiga e recompensas (dinheiro, armas, áreas/desbloqueios) sincronizados para todos.
   - **Sistema de Revive (sem fracasso imediato)**: ao morrer, interceptar a rotina de morte/Wasted antes do hospital ou *Mission Failed*; tela escura rápida (~1.5s), restaurar vida/estado, sair de veículos presos e renascer próximo ao parceiro vivo (1.5–2.5m). Em missão, ela só falha quando **todos** os jogadores caírem (configurável pelo Host).

2. **Cutscenes Sincronizadas**
   - Cutscenes rodam **simultaneamente para todos os jogadores**.
   - Suporte a **paths pré-mapeados/heurísticos** para que os parceiros apareçam e caminhem/olhem ao lado do protagonista nas cutscenes de IV, TLAD e TBoGT (com fallback seguro se uma cutscene ainda não tiver path customizado).
   - **Vote-to-Skip (Consenso)**: um jogador pode solicitar pular a cutscene; ela só pula quando todos concordarem (com indicador visual claro).
   - Skins escolhidas pelos jogadores aparecem nas cutscenes (com lip-sync/animação facial para o protagonista quando aplicável e vozes alternativas masculinas/femininas opcionais).

3. **Mundo Compartilhado**
   - Pedestres, personagens dentro de interiores, tráfego, polícia, nível de procurado (Wanted Stars), clima (weather), hora do dia e eventos globais sincronizados a partir do Host.
   - Isolamento de interiores tratado corretamente (portas, LODs, carga de interior e visibilidade).
   - **Friendly Fire** configurável (ON/OFF no menu `F9`): abrange balas, corpo a corpo, explosões, fogo e atropelamento.
   - **Política global de Cheats / Regras da Sessão**: opção no `F9` para bloquear cheats globalmente (inclusive para o Host) para manter estabilidade. Tráfego/clima/regras globais seguem o Host; cheats locais só afetam quem usou quando permitidos.

4. **Movimento, Combate, Física Euphoria & Veículos**
   - Sincronização em tempo real: andar, correr, pular, escalar, **sistema de cobertura (cover)**, mirar, atirar, drive-by, combate corpo a corpo, nadar, cair de moto/para-brisa, **ragdoll Euphoria**, recarregar e arremessar granadas/sticky bombs/pipe bombs.
   - **Veículos compartilhados**: dirigir de forma independente ou embarcar como **passageiro** em qualquer assento livre (incluindo caçambas/assentos especiais, barcos, motos, helicópteros e táxis).
   - Sincronização de: física/posição/rotação/velocidade, deformação/dano, pneus, faróis, buzina, sirene, porta-malas/portas, **estação de rádio**, cor/extras e interações especiais (ex.: paraquedas e APC/Buzzard no TBoGT, motos em formação no TLAD).

5. **Rede, Código de Convite & Compatibilidade**
   - Transporte **UDP confiável/não-confiável via ENet** (canais separados: críticos/confiáveis para missões/cutscenes/RPC, sequenciados/não-confiáveis para snapshots de movimento/veículos, voz em canal dedicado).
   - **Código de Convite (Invite Code)** no menu `F9` com descoberta automática via **UPnP / STUN / NAT-punching**, fallback para **relay TURN/próprio** quando ambos estiverem atrás de NAT simétrico, além de **LAN / VPN (Radmin/ZeroTier/Tailscale)** e modo opcional de Steam Networking se habilitado.
   - **Handshake de verificação de versão**: validar versão do protocolo do mod, episódio ativo (`IV`/`TLAD`/`TBoGT`) e compatibilidade de assets/game build (mensagem clara em caso de divergência, em vez de crash silencioso).
   - **Reconexão resiliente** e **pause não-bloqueante** (padrão configurável: ao contrário do pause forçado do LCT, o mundo continua para os demais por padrão, com opção do Host de pausar globalmente).

6. **Social, Customização, Áudio & Interface (`ImGui`)**
   - **Menu Principal `F9`**: criar/entrar em sessão (Invite Code, IP direto, LAN), lista de jogadores com ping e cor de ícone, status de missão + botão "Iniciar missão agora", toggle de Friendly Fire, política de cheats, opções de revive, voz, idiomas e debug de rede.
   - **Menu de Skins `F4`**: NPCs/pedestres nativos organizados por abas (homens, mulheres, gangues, serviços, personagens de história), pacotes extras e skins customizadas carregadas da pasta `coop/skins/` (com validação de episódio para não crashar por modelo inexistente).
   - **Menu de Animações `U`**: biblioteca de animações nativas/customizadas (emoções, poses, ações, danças), **animações duplas interativas** (aperto de mão, cumprimento, abraço, discussão etc.) onde o parceiro aceita com **`Y`**, suporte a **props na mão** (cigarro, bebida, celular, comida) e **gestos automáticos ao digitar no chat**.
   - **Chat de Texto & Voz por Proximidade**:
     - Chat de texto com histórico, timestamp e aviso de comandos.
     - Chat de voz (**Opus**) com **proximidade** (ex.: atenuação até ~60m, isolado por interior/dimensão) e opção de rádio/grupo ou push-to-talk.
   - **HUD & Name Tags**: apelido sobre a cabeça, barras de vida e colete, ícone de arma, estrelas de procurado, cor do jogador no radar/minimapa, indicador de votação de skip de cutscene.
   - **Localização**: suporte desde o início a `PT-BR` e `EN` (arquivos JSON/TOML extensíveis para `ES` e `RU`).

7. **Atividades Secundárias, Telefone & Conteúdo Exclusivo de DLCs**
   - **Base IV**: atividades de amizade (boliche, dardos, sinuca, bar/bebida, show/comédia, restaurantes), táxi, vigilante/most wanted, corridas de rua, carros do Stevie/Brucie.
   - **TLAD**: corridas de moto com taco de beisebol, guerras de gangue (Gang Wars), arm wrestling, air hockey, hi-lo, formação de comboio de motos e armas exclusivas (sawed-off, pipe bomb, assault shotgun, automatic 9mm, grenade launcher).
   - **TBoGT**: base jumping / paraquedas, Drug Wars, Cage Fighting, dança/champanhe nas boates, golf, armas exclusivas (sticky bomb, P90, DSR-1, explosive shotgun, gold SMG) e veículos (APC, Buzzard, Swift, etc.).

8. **Instalador Automático, Launcher & Gerenciador de Dependências**
   - **Detecção automática do GTA IV**: localizar a instalação de *Complete Edition* via Registro do Windows, Steam (`libraryfolders.vdf`), Rockstar Games Launcher ou seleção manual de pasta, validando a versão do `GTAIV.exe` (ex.: `1.2.0.59`).
   - **Download e instalação automática de todas as dependências** (a partir das fontes oficiais, com **versões fixadas (pinned)**, barra de progresso e **validação SHA-256**, além de modo cache/offline opcional):
     - **FusionFix** (`https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix`) — baixa e instala a versão compatível declarada no manifest do release.
     - **Ultimate ASI Loader** (`https://github.com/ThirteenAG/Ultimate-ASI-Loader`) — verifica se o FusionFix já fornece `dinput8.dll` para **não duplicar** nem causar conflito de ASI loaders.
     - **Visual C++ Redistributable x86** (Microsoft) — verifica instalação via registro e instala silenciosamente se ausente ou desatualizado.
     - **Arquivos do IV-COOP** (`plugins/ivcoop.asi`, `data/`, pastas `coop/skins/`, `coop/voices/`, config padrão).
   - **Detector de conflitos**: identificar e alertar antes de instalar caso existam mods/loaders conflitantes (ex.: `coopnet.asi` antigo do Liberty City Together, ASI loaders duplicados como `dsound.dll` + `dinput8.dll`, versões antigas de `ScriptHook`).
   - **Backup, Reparo e Desinstalação Limpa**: fazer backup dos arquivos substituídos e dos saves single-player antes de modificar a pasta do jogo, permitindo **reparar** ou **desinstalar** em 1 clique sem perder saves.
   - **Auto-updater opcional**: ao abrir o launcher, verificar atualizações do IV-COOP e compatibilidade do FusionFix para garantir que Host e parceiros usem exatamente a mesma versão.
   - **Modo GUI + CLI silencioso**: interface simples em Windows (PT-BR/EN) e flags de linha de comando (`--game-dir`, `--silent`, `--offline-cache`, `--uninstall`) para testes e automação.
   - **Respeito a licenças**: não commitar binários de terceiros no repositório; sempre baixar de releases oficiais ou permitir pacote offline gerado localmente.

---

### 3. Arquitetura Obrigatória (Feature-Sliced Design adaptada para C++20)

Organize o repositório em camadas estritas com verificação automática via `tools/fsd_check.py`:

```text
gtaiv-coop/
├── src/
│   ├── common/          # Tipos compartilhados, math, serialization, protocol schema, i18n, config
│   ├── net/             # ENet transport, NAT-punch/UPnP/STUN/relay, invite codes, snapshot buffer
│   ├── game/            # RAGE hooks (MinHook), pattern scanner, version table (CE 1.2.0.59+), wrappers de nativos, episode guard
│   ├── features/        # Slices independentes (não podem importar internals de outros slices!)
│   │   ├── session/     # Lobby, handshake, reconnect, host migration stub, backup de save
│   │   ├── player_sync/ # Movimento, combate, cobertura, ragdoll Euphoria, revive, friendly fire
│   │   ├── vehicle_sync/# Direção, passageiros, dano, rádio, física, veículos de DLC
│   │   ├── world_sync/  # Peds, tráfego, polícia/wanted, clima, hora, interiores
│   │   ├── mission_sync/# SCO tracker, marker gather, Y force-start, objetivos, recompensas, blips
│   │   ├── cutscene_sync/# Sync simultâneo, vote-to-skip, partner paths, lip-sync/vozes
│   │   ├── activities/  # Telefone, minigames e side-jobs (IV / TLAD / TBoGT)
│   │   ├── skins/       # Menu F4, loader seguro por episódio, custom skins
│   │   ├── animations/  # Menu U, solo/duplas (Y), props, gestos no chat
│   │   └── comms/       # Chat texto, voz Opus por proximidade, isolamento de interior
│   ├── ui/              # Dear ImGui overlays, F9/F4/U, HUD/name tags, notificações
│   ├── client/          # Entry point ASI (DllMain, compatibilidade Ultimate ASI Loader + FusionFix)
│   ├── server/          # (Opcional) Dedicated relay / signaling server para invite codes e NAT simétrico
│   └── installer/       # Instalador/Launcher automático (detecção Steam/RGL, FusionFix, ASI Loader, VC++ x86, backup/rollback, updater)
├── data/
│   ├── episodes/        # Manifests de assets, armas, veículos e cutscenes por episódio (iv, tlad, tbogt)
│   ├── cutscenes/       # Paths de parceiros por cutscene (JSON)
│   ├── installer/       # Manifest de dependências com versões fixadas, URLs oficiais e hashes SHA-256
│   └── locales/         # pt-BR.json, en-US.json
├── tools/               # fsd_check.py, sco_analyzer, protocol_gen, package_release.py
└── tests/               # Testes unitários (Catch2/GTest) para protocolo, serialização, interpolação e regras
```

**Regras técnicas inegociáveis:**
- **Linguagem & Build**: C++20, CMake (MSVC / Visual Studio 2022+ x86 — lembre-se que **GTA IV é 32-bit x86**!).
- **Compatibilidade FusionFix**: carregar via `plugins/ivcoop.asi` (Ultimate ASI Loader), nunca sobrescrever `dinput8.dll` do FusionFix.
- **Sem offsets mágicos espalhados**: toda assinatura/endereço de memória deve ficar isolada em `src/game/signatures/` com validação de bytes e log amigável se falhar.
- **Segurança de Episódio**: toda criação de modelo/arma/veículo/animação deve passar pelo `EpisodeGuard` verificando `GET_CURRENT_EPISODE` antes de requisitar streaming.
- **Crash Isolation**: handler SEH com geração de minidump e `ivcoop_crash.log` com estado de rede, episódio e últimas 50 mensagens de protocolo.

---

### 4. Estratégia em Fases (Milestones Verificáveis)

- **Fase 0 — Fundação & Skeleton**: Estrutura CMake x86 + `fsd_check.py` + `ivcoop.asi` carregando no GTA IV CE 1.2.0.59 junto com FusionFix + ImGui mínimo (`F9`) + detecção de episódio + crash logger + testes unitários base + manifest inicial de dependências do instalador (`data/installer/`).
- **Fase 1 — Rede & Sync Básico (2–4 jogadores)**: ENet + Invite Code + LAN/VPN + handshake de versão/episódio + spawn de parceiros remotos + interpolação de movimento/rotação/animações básicas + entrada/saída de veículos como passageiro.
- **Fase 2 — Combate, Física & Mundo Compartilhado**: Mirar/atirar/cover/drive-by/Euphoria ragdoll + dano de veículos/rádio/buzina/sirene + tráfego/peds/polícia/wanted/clima/hora + Revive system + Friendly Fire + política de cheats.
- **Fase 3 — Motor de Missões & Cutscenes (Base IV)**: Análise de `.sco` do jogo base + marker gather + `Y` force-start + sync de objetivos/legendas/blips/checkpoints/recompensas/áudios + cutscenes simultâneas com vote-to-skip e primeiros paths de parceiros + backup automático de save.
- **Fase 4 — Social, Skins, Animações, Voz & UI Completa**: `F4` Skins + `U` Animações (solo/duplas `Y`/props/gestos) + chat de texto + voz Opus por proximidade/interior + HUD/name tags + localização `PT-BR`/`EN`.
- **Fase 5 — DLCs Completas (TLAD & TBoGT) + Atividades**: Manifests e `EpisodeGuard` completos para TLAD e TBoGT + missões, cutscenes e armas/veículos exclusivos + atividades de amizade e side-jobs em grupo.
- **Fase 6 — Resiliência, Instalador Automático & Release**: Signaling/TURN relay para NAT simétrico, testes de perda de pacote/latência (jitter simulator), auditoria de performance (60+ FPS), **instalador/launcher GUI completo** (baixa e instala **FusionFix**, Ultimate ASI Loader sem duplicação, VC++ x86 e IV-COOP com SHA-256, backup/rollback, detecção de conflitos e auto-updater), empacotamento de release e documentação.

---

### 5. Instrução de Execução (Para o Orquestrador)
Antes de escrever código:
1. Leia `AGENTS.md` e os perfis dos subagentes em `agents/`.
2. Consulte `docs/FEATURE_PARITY_MATRIX.md` para não omitir nenhuma funcionalidade.
3. Divida o trabalho entre os 8 subagentes especialistas mantendo contratos claros de interface e fronteiras de diretório (sem dois agentes editando o mesmo arquivo simultaneamente).
4. Comece sempre apresentando o plano da **Fase atual** com critérios objetivos de validação e comandos de build/teste.
