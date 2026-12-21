# Matriz de Paridade de Funcionalidades: SA:COOP → IV-COOP

Referência de origem: [`Karimov-Akbar/sa-coop`](https://github.com/Karimov-Akbar/sa-coop)  
Referência de lições aprendidas: *Liberty City Together* (`coopnet.asi`, v0.2.0-alpha)

| Categoria | Funcionalidade no SA:COOP | Adaptação / Melhoria no IV-COOP (GTA IV + TLAD + TBoGT) | Episódios | Fase |
| :--- | :--- | :--- | :--- | :--- |
| **Sessão & Rede** | 2 a 4 jogadores | 2 a 4 jogadores (supera limite de 2 do LCT) | Todos | 1 |
| **Sessão & Rede** | Host-Authoritative (save do Host manda) | Host dita episódio, mundo e progresso; backup automático de save antes de jogar | Todos | 1 / 3 |
| **Sessão & Rede** | Invite Code + UPnP / NAT-punch / Relay TURN | ENet UDP + Invite Code + UPnP/STUN/NAT-punch + servidor relay opcional + LAN/VPN + **convite pela Steam** (lobby privado + P2P da Valve, pela sessão Steam do próprio GTA IV; o SA:COOP usa o Spacewar 480) | Todos | 1 / 6 |
| **Sessão & Rede** | Progressão própria do parceiro (dinheiro, look, skills) | Perfil co-op local por jogador (dinheiro, armas, roupas/skin, stats) isolado do save SP | Todos | 1 / 4 |
| **Sessão & Rede** | Handshake & compatibilidade | Validação de protocolo, episódio (`GET_CURRENT_EPISODE`) e versão do executável | Todos | 1 |
| **Sessão & Rede** | Pause não-destrutivo | Diferente do pause forçado do LCT: pause local por padrão, pause global opcional | Todos | 2 |
| **Campanha** | Iniciar missão quando todos no marcador | Marcadores sincronizados; UI no `F9` mostra quem falta | Todos | 3 / 5 |
| **Campanha** | Forçar início com `Y` (teleportar distantes) | Tecla `Y` puxa ausentes; prompt para Host quando parceiro chega primeiro | Todos | 3 / 5 |
| **Campanha** | Legendas, blips, checkpoints, timers, recompensas | Hook nas nativas/estado de script RAGE para replicar UI, blips, rotas, timers e prêmios | Todos | 3 / 5 |
| **Campanha** | Falas/vozes de personagem fora de cutscenes | Replicação de eventos de áudio/diálogo em missão (incluindo ligações importantes) | Todos | 3 / 5 |
| **Revive** | Intercepta morte, 1.5s tela escura, respawn no parceiro | Intercepta `Wasted`/morte antes do hospital; missão só falha se todos caírem (toggle Host) | Todos | 2 |
| **Cutscenes** | Cutscenes simultâneas para todos | Disparo sincronizado de cutscenes em IV/TLAD/TBoGT | Todos | 3 / 5 |
| **Cutscenes** | Paths de parceiros nas cutscenes | Manifestos JSON de paths por episódio + fallback automático próximo ao protagonista | Todos | 3 / 5 |
| **Cutscenes** | Consenso / Vote-to-Skip | Pedido de skip com contador visual (`X/N prontos`) | Todos | 3 |
| **Cutscenes** | Skins + lip-sync + vozes masc/fem | Aplicação segura de skin nas cutscenes com lip-sync e voice pack alternativo | Todos | 4 / 5 |
| **Mundo** | Pedestres, interiores, tráfego, polícia, clima, hora | Sync autoritativo do Host + carregamento consistente de interiores e LODs | Todos | 2 |
| **Mundo** | Friendly Fire toggle (`F9`) | Dano entre jogadores (bala, melee, explosão, fogo, carro) ligado/desligado pelo Host | Todos | 2 |
| **Mundo** | Bloqueio global de cheats (`F9`) | Política global de cheats aplicada inclusive ao Host para evitar desync | Todos | 2 |
| **Gameplay** | Andar, mirar, atirar, melee, nadar, cair de moto | + **Sistema de cobertura (cover)**, **ragdoll Euphoria**, recarga, explosivos/throwables | Todos | 1 / 2 |
| **Veículos** | Dirigir ou ser passageiro, rádio, buzina, tuning, dano | + Sirene, faróis, portas, para-brisa, carros/motos/barcos/helicópteros, táxi | Todos | 1 / 2 |
| **DLC Específico** | N/A (exclusivo do GTA IV) | `EpisodeGuard` + **TLAD** (formação de motos, Gang Wars, armas) + **TBoGT** (paraquedas, APC, Buzzard, sticky bombs, Drug Wars) | TLAD / TBoGT | 5 |
| **Atividades** | Side jobs e atividades juntos | Boliche, dardos, sinuca, bar, restaurantes, corridas, vigilante, atividades TLAD/TBoGT | Todos | 5 |
| **Skins (`F4`)** | Abas NPC + pacotes + skins customizadas | Menu `F4` com abas + pasta `coop/skins/` filtradas por episódio | Todos | 4 |
| **Animações (`U`)** | Solo, duplas (`Y`), props, gestos no chat | Menu `U` com dicionários RAGE + duplas com aceite `Y` + props + gestos ao digitar | Todos | 4 |
| **Comunicação** | Chat de texto + Voz por proximidade (~60m / interior) | Chat de texto + **Opus** com atenuação por distância e isolamento por interior | Todos | 4 |
| **HUD & UI** | Menu `F9` + name tags (HP, colete, arma, wanted) | ImGui `F9` + name tags 3D→2D + cores customizáveis no radar/minimapa | Todos | 1 / 4 |
| **Idiomas** | Multilíngue (EN/RU) | Sistema i18n JSON com **PT-BR** e **EN** nativos (extensível para ES/RU) | Todos | 0 / 4 |
| **Instalação** | Instalador/launcher PC | **Instalador automático 1-clique**: detecta GTA IV (Steam/RGL), baixa/instala **FusionFix**, **Ultimate ASI Loader** (sem duplicar), **VC++ x86** e **IV-COOP** com SHA-256, detecta conflitos, faz backup/rollback de arquivos e saves + auto-updater | Todos | 0 / 6 |
| **Crossplay** | PC ↔ Android (no SA:COOP) | Não aplicável (GTA IV não possui port Android oficial); foco em PC Steam/RGL/CE x86 | N/A | — |
