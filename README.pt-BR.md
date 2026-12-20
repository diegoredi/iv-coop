# IV-COOP — Cooperação na História de GTA IV (Base + TLAD + TBoGT)

*[English](README.md) · Português*

Projeto open-source para jogar o modo história de **Grand Theft Auto IV: Complete Edition (`1.2.0.59`)** em modo cooperativo (**2 a 4 jogadores**), incluindo **The Lost and Damned (TLAD)** e **The Ballad of Gay Tony (TBoGT)**, com paridade de funcionalidades com o [`Karimov-Akbar/sa-coop`](https://github.com/Karimov-Akbar/sa-coop) e **instalador automático** com **FusionFix**, **Ultimate ASI Loader** (sem duplicação) e **Visual C++ x86**.

## Status atual

O transporte ENet, o código de convite, o handshake e a sincronização básica foram exercitados em loopback com até quatro participantes. O `ivcoop.asi` usa o tick de scripts do GTA IV Complete Edition 1.2.0.59 e carrega junto com o FusionFix. O relay já foi usado para conectar dois jogadores no jogo. A validação completa de movimento, embarque e dos recursos da Fase 2 continua pendente. [Estado atual e últimas verificações](HANDOFF.md)

### Componentes
- **Arquitetura C++20 Feature-Sliced Design (`src/`)** + **`CMakeLists.txt` / `CMakePresets.json` (Win32 x86)**:
  - `src/common/` — tipos compartilhados, protocolo binário (`ByteWriter`/`ByteReader`), **Invite Code** (Crockford Base32 + CRC-16), i18n, crash breadcrumb report.
  - `src/net/` — ENet UDP, descoberta LAN e `SnapshotBuffer` com interpolação e extrapolação limitada.
  - `src/game/` — `EpisodeGuard` (`0=IV`, `1=TLAD`, `2=TBoGT`), ponte RAGE e assinaturas de tick de script e lookup de nativas para CE `1.2.0.59`.
  - `src/features/` — 10 slices isolados (`session`, `player_sync`, `vehicle_sync`, `world_sync`, `mission_sync`, `cutscene_sync`, `activities`, `skins`, `animations`, `comms`).
  - `src/ui/`, `src/client/`, `src/server/` — menu F9 em texto nativo do jogo, `plugins/ivcoop.asi` e relay UDP de porta única. As builds beta incluem o relay e oferecem conexão direta como alternativa. [Configuração do relay](docs/RELAY.md)
- **Manifests (`data/`)**: `episodes/{iv,tlad,tbogt}.json`, `cutscenes/{schema,default_fallback}.json`, `protocol/packets.json`, `locales/{pt-BR,en-US}.json` e `installer/dependencies.json`.
- **Instalador Automático (`src/installer/`)** — CLI + GUI Tkinter (`launch_installer.bat`):
  - Auto-detecção do GTA IV via Steam (`libraryfolders.vdf`), Rockstar Games Launcher e Registro do Windows (já detectou localmente `1.2.0.59` + `TLAD` + `TBoGT` em modo read-only!).
  - Download oficial com validação **SHA-256** (ou cache offline), deduplicação de `dinput8.dll` após FusionFix, verificação de `VC++ x86`, detector/quarentena de conflitos (`coopnet.asi`, loaders duplicados, `ScriptHook` legado), backup reversível (`ivcoop_backup/`) e desinstalação preservando saves.
- **Tooling (`tools/`)**: `fsd_check.py`, `sco_analyzer/sco_inspector.py`, `package_release.py` e `check_env.ps1`.
- **Testes automatizados (`tests/`)** — serialização, interpolação, integração ENet com 2–4 jogadores, rejeição de versão/episódio, entrada tardia e assentos. A suíte Python cobre o instalador e a integridade do repositório.

## Teste manual da Fase 1

1. Em cada máquina, use o build Win32 de `ivcoop.asi` como `plugins/ivcoop.asi` com Ultimate ASI Loader e carregue o mesmo episódio no GTA IV CE `1.2.0.59`.
2. No host, abra **F9**, use **1** para criar a sessão, aguarde a confirmação do relay e use **5** para copiar o código. No parceiro, copie o código para a área de transferência, abra **F9** e use **2**. Em LAN, o F9 mostra o host e a ocupação. Se houver mais de uma sessão compatível, use **8** para escolher pelo nome ou endereço e **3** para entrar na sessão exibida. Depois de desconectar, use **F9 → 7** para voltar à última sessão que aceitou sua entrada, enquanto ela continuar aberta. Se o host recriar a sessão, use o convite novo. A porta padrão da sessão é UDP `7788` e a descoberta usa UDP `7789`.
3. Confira a lista de jogadores e o movimento dos personagens remotos ao andar, correr, virar e parar. Depois de um reaparecimento distante ou de uma pausa longa nas atualizações, confira se a réplica retoma na posição nova sem percorrer posições antigas. Se uma máquina ficar com o jogo pausado, confira ao retomar se as posições antigas acumuladas foram descartadas e se as entradas e saídas de veículos continuam consistentes. Para testar veículos, um jogador dirige um `TAXI` ou `TAXI2`. Outro jogador se aproxima da réplica, usa **F9 → 6** para ocupar um assento livre e sai com o controle normal do jogo. Confira o embarque e a saída nas duas telas. Use **F9 → 4** para desconectar e conferir a remoção dos personagens remotos.
4. Peça ao motorista que abandone o táxi enquanto o passageiro ainda está a bordo. Confira se o veículo para na mesma posição para o host e o passageiro, e se o passageiro consegue desembarcar. Repita com o motorista desconectando enquanto o host continua na sessão. Em outro teste, desconecte pelo **F9 → 4** enquanto estiver como passageiro de uma réplica e confira se o jogador sai antes de ela sumir. Repita em IV, TLAD e TBoGT, incluindo uma tentativa entre episódios diferentes para conferir a rejeição do handshake.
5. Com três jogadores, deixe um dirigir e peça aos outros dois que tentem ocupar o mesmo assento quase ao mesmo tempo. Confira que o host mantém um passageiro nesse assento e que o outro consegue embarcar em um lugar livre. Para testar a entrada tardia, deixe um passageiro no táxi parado, sem motorista, e confira se quem entrar na sessão depois vê o veículo e o ocupante.

Pelo relay, os jogadores usam a porta UDP `7788` do servidor Proxmox sem encaminhar portas nos próprios roteadores. Para escolher o endereço anunciado em uma sessão direta por VPN ou outra interface, use `IVCOOP_IPV4`. `IVCOOP_LANG=pt-BR` seleciona português e `IVCOOP_NAME` define o nome na sessão.

## Atualizar antes de abrir o GTA IV

Abra `IV-COOP.exe` no pacote do launcher separado para jogar. Ele identifica a versão do GTA IV e baixa as dependências ausentes das fontes oficiais, com verificação SHA-256. Se o FusionFix já instalar o Ultimate ASI Loader x86, o launcher aproveita essa cópia. Pode ser necessário autorizar o Windows a instalar o Visual C++ x86 ou gravar na pasta do jogo. Depois de validar as dependências, o launcher atualiza `plugins/ivcoop.asi` quando necessário e inicia o GTA IV pelo fluxo oficial da Steam ou da Rockstar. Se houver um conflito ou uma instalação falhar, ele mostra o motivo e interrompe a abertura do jogo.

[Configuração do servidor HTTPS e do botão Jogar na Steam](docs/AUTOUPDATE.md)

## Comandos úteis
```powershell
# Verificar ambiente e inspecionar GTA IV (somente leitura)
powershell -ExecutionPolicy Bypass -File tools\check_env.ps1

# Checar regras FSD e rodar testes unitários
python -m pip install -r src/installer/requirements-launcher.txt
python tools\fsd_check.py
python -m unittest discover -s tests -v

# Visual Studio 2022 Build Tools com C++ x86 e CMake 3.24+
cmake --preset win32-release
cmake --build --preset win32-release
ctest --preset win32-release

# Abrir o instalador gráfico (GUI)
src\installer\launch_installer.bat

# Rodar o instalador em modo inspeção / dry-run (não altera arquivos)
python src\installer\ivcoop_installer.py --inspect
python src\installer\ivcoop_installer.py --dry-run

# Gerar pacote de release limpo (sem binários de terceiros)
python tools\package_release.py --version 0.1.0-dev
```

## Prompt Mestre & Agentes
- [`HANDOFF.md`](./HANDOFF.md) — Estado atual, último passo feito pela IA e pendências (todo agente lê antes e atualiza depois de cada tarefa).
- [`MASTER_PROMPT.md`](./MASTER_PROMPT.md) — Especificação completa e roadmap (Fases 0 a 6).
- [`AGENTS.md`](./AGENTS.md) — Regras globais do workspace no Antigravity.
- [`docs/FEATURE_PARITY_MATRIX.md`](./docs/FEATURE_PARITY_MATRIX.md) — Paridade completa `sa-coop` → `iv-coop`.
- [`agents/`](./agents/) — 8 agentes especialistas + [`antigravity_definitions.json`](./agents/antigravity_definitions.json).
- [`.agents/skills/gtaiv-coop-dev/SKILL.md`](./.agents/skills/gtaiv-coop-dev/SKILL.md) — Skill de workflow do Antigravity.

## Contribuindo
O projeto é aberto a contribuições: veja [`CONTRIBUTING.md`](CONTRIBUTING.md). Testes no jogo com o `ivcoop.log` dos dois PCs ajudam muito.

## Licença
Distribuído sob a [licença MIT](LICENSE).

*IV-COOP é um projeto de fãs, sem afiliação com a Rockstar Games ou a Take-Two Interactive. Grand Theft Auto IV é marca de seus respectivos donos; é preciso ter uma cópia legítima do jogo. O repositório não contém arquivos do jogo nem binários de terceiros.*
