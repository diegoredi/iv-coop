# HANDOFF — Estado atual do IV-COOP para agentes de IA

> **Leia este arquivo antes de começar qualquer tarefa e atualize-o ao terminar cada tarefa.**
> Ele é a memória compartilhada entre agentes (Claude, Antigravity/Gemini, Codex etc.). A regra está em `AGENTS.md` → "Registro de Handoff".

## Como atualizar (obrigatório para todo agente)
1. **Ao começar:** leia "Último passo", "Próximos passos" e "Pendências conhecidas" para não repetir nem desfazer trabalho.
2. **Ao terminar cada tarefa** (mesmo pequena, mesmo se falhar ou ficar pela metade):
   - Reescreva **"Último passo"** com o que acabou de ser feito.
   - Adicione uma linha **no topo** do **"Histórico"** (mais recente primeiro).
   - Ajuste **"Estado atual"**, **"Próximos passos"** e **"Pendências conhecidas"** se mudaram.
3. Seja factual: diga o que foi **verificado** (build, testes, jogo) e o que **não** foi. Nunca registre como pronto algo não testado.
4. **Nunca** escreva senhas, chaves privadas, tokens ou dados pessoais aqui. Cite apenas o caminho onde ficam.
5. Formato da linha do histórico: `AAAA-MM-DD — <agente> — <o que foi feito> — <verificação> — <arquivos/rev. publicada>`.

---

## Último passo
**2026-12-22 — Claude (Claude Code) — rev. 64 (`0.1.63-phase3-beta`) PUBLICADA, NÃO testada no jogo**
- A pedido do usuário. Traz as correções do teste da rev. 63 (passo abaixo). Protocolo 5, launcher 2.1 sem mudança.
- **Publicado e verificado (assinatura + SHA pelas três URLs públicas):** GitHub `v0.1.63-rev64` (latest; asi `71e1a23e…`, sem IP), Proxmox `beta/v2/` (mesmo asi) e `beta/` (asi `59d04ceb…`, com relay).
- **Verificado:** builds sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **Próximo:** teste a dois com OS DOIS na rev. 64: disputar o volante do mesmo carro, trocar motorista e carona, correr em linha reta, briga, batida que arremessa, sair do carro logo após atirar, skin no apartamento, Isaac Roth. Perguntar ao usuário se ele foi parar a mais de ~3 m no caso do carro duplicado.

### Passo anterior — correções do teste da rev. 63 (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — correções do teste da rev. 63 (carro duplicado, corrida, briga, pós-acidente, sair do carro). NÃO publicado, NÃO testado no jogo (entra na rev. 64)**
- **Relato do usuário:** ao assumir o volante, o carro duplicou e ele foi jogado para longe.
- **Carro duplicado (causa lida nos dois logs e no código):** (1) o pedido do carro pelo convidado vencia em 0,85 s, antes de ele chegar à porta, e o host retomava o carro; (2) o host começou a entrar no mesmo carro e, enquanto sentava, `CollectWorldEntities` descartava o número dele; ao sentar, o carro foi anunciado com número novo (`car 1` em vez de `2147483649`); (3) o convidado criou um segundo carro em cima do seu e a física o empurrou ~3 m (22:42:56). **Nenhum salto grande de posição aparece nos dois logs:** se o usuário foi parar muito mais longe, foi outro evento.
- **Correção:** o pedido vale enquanto o jogador caminha até a porta (`EntryApproach`); o host mantém o número do carro em que está entrando; o carro recusado volta para o trânsito em vez de sobrar como segunda cópia. Se os dois quiserem o volante, fica com quem pediu primeiro.
- **Corrida (causa provada no executável, `0xA2A180`):** segurar SPRINT só corre; disparar exige toques repetidos. A cópia segurava o botão; agora toca quando o parceiro passa de 5,8 m/s. Constantes no RESEARCH dos player peds.
- **Briga:** a posição é corrigida quando a distância passa de 1,2 m, e a cópia é recolocada acima de 3 m por 0,7 s.
- **Pós-acidente:** a cópia caída ou levantando, com o parceiro já de pé e a mais de 2,5 m, é recolocada em 0,4 s; quem é arremessado longe cai no lugar certo, com a velocidade do parceiro.
- **Sair do carro (achado agora):** a cópia ficava 2–4 s sentada depois que o parceiro saía. Causa provável: o fim do drive-by apagava a tarefa de sair. Corrigido, com limite de 1,8 s (`SeatExit`), e ela não aparece mais no teto do carro.
- **Vida da cópia em 200:** não é defeito. Sem fogo amigo ela é invencível, e a vida mostrada ao jogador é a real.
- **Não mexido:** cópia do motorista que sai do banco quando o carona entra (volta em ~0,1 s, causa desconhecida); `IS_VEH_WINDOW_INTACT`; obstáculo em que o parceiro fica pendurado.
- **Verificado:** build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0. O teste do seguidor agora imita a energia de corrida do jogo; com ela, a 30 quadros/s a folga aceita subiu para 0,4 m de lado e 1,1 m atrás (medido 0,36 e 1,02).
- **Próximo:** publicar a rev. 64 se o usuário pedir. Teste a dois: os dois disputando o volante do mesmo carro, trocar motorista e carona, correr em linha reta, briga, batida que arremessa, sair do carro logo após atirar; e o que falta da rev. 63 (skin no apartamento, Isaac Roth).

### Passo anterior — teste a dois da rev. 63 lido (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — teste A DOIS da rev. 63 lido (22:41:25–22:45:21, Steam; o amigo foi o host, o usuário entrou como convidado): sem crash registrado; volante resolvido; a pé piorou; NADA corrigido ainda**
- **Confirmado — volante:** `steer` 0,00 em linha reta e acompanha as teclas nas curvas, nos dois PCs; freio preso em 18 de 7478 quadros com o carro andando; diferença de posição até 2,2 m (a ~30 m/s), 0 teleportes; ladeira em média 4° de diferença, pico 26° às 22:44:02–06.
- **Defeito 1 — a cópia não corre na velocidade máxima (o principal):** com SPRINT segurado o jogador real vai a 7,0–7,4 m/s e a cópia fica em 3,4–5,5 m/s, nos dois PCs, também na rev. 61 (pico isolado de 6,8). Em linha reta (22:44:42–43 e 22:44:50–51 no host) a distância cresce ~3 m por segundo, até 8,7 m. Isso explica o atraso das escadas e o "too far" de 22:41:31; seguir o rastro não resolve se ela é mais lenta. **Hipótese, não provada:** o jogo trata o pad da cópia como controle de console, em que segurar o botão é correr e só TOCAR repetidamente é disparar; o teclado do jogador real dispara segurando. Conferir no executável e, se for isso, pulsar o SPRINT quando o parceiro passar de ~5,5 m/s.
- **Defeito 2 — briga:** a cópia briga, mas em `MELEE` (dela ou do parceiro) o seguidor não corrige a posição (`busy` em `path_follower.hpp`) e a cópia anda a ~1,7 m/s: ficou de 2 a 10 m longe das 22:44:52 às 22:45:21, batendo no lugar errado. Corrigir quando a distância passar de ~2 m.
- **Defeito 3 — depois do acidente:** às 22:44:22 o convidado foi arremessado do carro a 11 m/s; a cópia caiu ao lado do carro e só foi ao lugar 4 s depois (16,7 m). Às 22:44:31–36, no outro PC, a cópia do motorista ficou ~5 s em `getting up` enquanto ele já corria (17 m). A espera "não interromper quem levanta" é longa demais com essa distância.
- **Repetido:** a cópia do motorista saiu do banco quando o carona entrou (1 vez em cada PC), recolocada em ~0,1 s; vida da cópia sempre 200; `IS_VEH_WINDOW_INTACT` falhou no PC do convidado.
- **Menor:** no PC do host, `Steam: a Steam call faulted` 13 s depois do fim da sessão (talvez ao fechar o jogo). Tomar um carro que o host ocupava foi recusado (22:42:53), como previsto.
- **NÃO testado:** troca de skin no apartamento (nenhuma troca de skin nos dois logs), ou seja, a correção da rev. 63 continua sem prova; Isaac Roth.
- **Próximo:** corrigir 1, 2 e 3 se o usuário pedir.

### Passo anterior — rev. 63 publicada (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — rev. 63 (`0.1.62-phase3-beta`) PUBLICADA, NÃO testada no jogo**
- A pedido do usuário. Traz a correção da troca de skin em interiores (passo abaixo) e tudo da rev. 62. Protocolo 5, launcher 2.1 sem mudança.
- **Publicado e verificado (assinatura + SHA pelas três URLs públicas):** GitHub `v0.1.62-rev63` (latest; asi `158ae1dd…`, sem IP), Proxmox `beta/v2/` (mesmo asi) e `beta/` (asi `683b16dc…`, com relay).
- **Verificado:** builds sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **Próximo:** (1) sozinho: trocar a skin no apartamento e sair pela porta; (2) a dois, OS DOIS na rev. 63, sem Alt+Tab: carro (na timeline, `steer` perto de 0 em linha reta), escada do prédio, escalar, briga, prédio juntos, Isaac Roth.

### Passo anterior — trocar de skin dentro do prédio (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — trocar de skin dentro do prédio. NÃO publicado, NÃO testado no jogo (entra na rev. 63)**
- **Relato do usuário:** ao trocar a skin no apartamento, as paredes somem e ele não consegue sair.
- **Causa (confirmada na timeline da rev. 61):** `CHANGE_PLAYER_MODEL` cria um corpo novo e o jogo o registra na rua: às 22:12:59 (host) e 22:13:09 (convidado) o `place:` passou de `indoors (room 0x…)` para `outside (room 0x00000000)` na mesma posição, e assim ficou até o fim do log. O parceiro recebe a mesma sala errada (`taken out of a room they left`).
- **Correção:** a sala é guardada antes da troca e devolvida no mesmo tick; por 2 s, se o jogo desfizer e o jogador continuar no mesmo lugar (1,5 m), é devolvida de novo (`RoomKeeper` em `partner_rules.hpp`, `KeepLocalRoom`). Log: `Skin changed indoors: the player is back in their room.`
- **Verificado:** build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **Próximo:** publicar a rev. 63 se o usuário pedir; testar trocando a skin no apartamento e saindo pela porta (dá para testar sozinho). O roteiro a dois da rev. 62 (abaixo) continua pendente.

### Passo anterior — rev. 62 publicada (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — rev. 62 (`0.1.61-phase3-beta`) PUBLICADA, NÃO testada no jogo**
- A pedido do usuário. Traz as correções do teste da rev. 61 (passo abaixo). Protocolo 5, launcher 2.1 sem mudança.
- **Publicado e verificado (assinatura + SHA pelas três URLs públicas):** GitHub `v0.1.61-rev62` (latest; asi `33632f2f…`, sem IP), Proxmox `beta/v2/` (mesmo asi) e `beta/` (asi `6e9ef705…`, com relay).
- **Verificado:** builds sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **Próximo:** teste a dois com OS DOIS na rev. 62, sem Alt+Tab: carro (na timeline, `steer` perto de 0 em linha reta), a escada do prédio, escalar, briga, prédio juntos e Isaac Roth.

### Passo anterior — correções do teste da rev. 61 (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — correções do teste da rev. 61. NÃO publicado, NÃO testado no jogo (entra na rev. 62)**
- **Volante à esquerda:** o controle 92 deixou de ser enviado e lido como botão; na cópia fica sempre em 128 (`kSteerAxis`, `control_codec.hpp`). O lugar do bit foi mantido, então o protocolo continua 5 e quem recebe de uma rev. antiga também ignora o bit.
- **Escada:** quando a cópia está atrasada, segue o rastro por onde o parceiro passou, ponto a ponto, em vez de ir em linha reta (`FollowTrail`/`TrailTarget`, `path_follower.hpp`). Um teste novo com canto de parede reproduz o defeito no código antigo e passa no novo.
- **Escalada:** em 22:13:01–05 a cópia estava presa do outro lado de uma parede (x = 607,3) e por isso escalou atrasada. "Preso" agora é medido pelo chão percorrido (menos de 0,4 m em 1 s), não pela velocidade instantânea, que tremia. **Não resolvido:** em 22:12:39 a cópia passou direto pelo obstáculo em que o parceiro ficou pendurado; o mesmo pulo teve outro resultado.
- **Congelamentos de 6 e 11 s:** o usuário confirmou que deu Alt+Tab; o jogo para em segundo plano. Não é defeito do mod.
- **Limite conhecido:** se o motorista dirigir pelo mouse, as rodas da cópia não mostram o esterço (esse eixo não é enviado); posição e direção do carro continuam certas.
- **Verificado:** build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **Próximo:** publicar a rev. 62 se o usuário pedir e repetir o teste a dois: carro (na timeline, `steer` deve ficar perto de 0 em linha reta), a escada do prédio, escalar, e o que faltou (briga, prédio juntos, Isaac Roth).

### Passo anterior — teste a dois da rev. 61 lido (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — teste A DOIS da rev. 61 lido (22:09:07–22:13:13, Steam, ping ~30 ms): sem crash registrado; causa do volante do carro achada; NADA corrigido ainda**
- **Confirmado nos números:** carro em movimento a no máximo 0,3 m do real (fora do congelamento abaixo) e inclinando com a ladeira (diferença de orientação média 4–5°, pico 13°); câmera de andar certa (0–1° de erro); nenhuma queda da cópia; a cópia saiu da cobertura quando o parceiro mirou; as skins (inclusive os dois pedestres novos) chegaram ao outro PC; a cópia do motorista saiu do banco 2 vezes (uma em cada PC, quando o jogador local entrou de carona) e foi recolocada.
- **Defeito 1 — volante todo à esquerda (causa provada no executável e nos logs):** o controle 92 da nossa tabela (`MOVE_KEY_STUNTJUMP`) é, para o jogo, um eixo de direção que repousa em 128 (`0x8EFAA0`: se for diferente de 0x80, vira `255 - valor` e manda na direção). `control_codec.hpp` o envia como BOTÃO: 128 > 127 conta como apertado, chega 255 e o jogo lê esquerda total em todo quadro. `ApplyDriverInputs` puxa de volta e os dois brigam: `steer` ficou entre 0,30 e 1,00 com o carro andando, 0,71 com o motorista sem tocar em nada. **Correção:** tirar esse controle de `kDriving` e ignorar o bit ao desempacotar (sem mudar a ordem dos bits), deixando 128.
- **Rodas travadas:** com o carro andando, o freio ficou preso em 11 de 5641 quadros. A hipótese do freio NÃO se confirmou; a derrapagem relatada na rev. 59 vem provavelmente do defeito 1 (que já existia lá). Só parado, antes de sair, o carro aparece com freio de mão.
- **Defeito 2 — a pé, atraso e escada:** mediana 0,2–0,3 m, mas mais de 2 m em 19 dos 228 segundos a pé, pico 6,2 m. Os dois piores (22:09:13 no host, 22:12:16 no convidado) são na mesma escada, perto de (600, 1400): a cópia, atrasada, vai em linha reta para o ponto atual do parceiro, corta a curva, prende na lateral e é recolocada. Leitura da causa pelas posições; não provada. Ideia: seguir o rastro ponto a ponto quando estiver atrasada.
- **Defeito 3 — escalada:** repetida, mas ~1 s atrasada (22:13:06), com 3 m de diferença por ~3 s.
- **Congelamentos no host (causa desconhecida):** quadros de 6,3 s (22:10:21) e 10,7 s (22:11:24); o segundo deixou o carro 166 m para trás e fora do lugar por ~5 s. O convidado teve um de 2,0 s às 22:11:29. Pode ser Alt+Tab/pausa: perguntar ao usuário. O log não diz.
- **Menores:** `IS_VEH_WINDOW_INTACT` falhou nos dois PCs (só vidros); vida da cópia sempre 200.
- **Não testado:** briga, prédio com o parceiro, Isaac Roth. O log não prova se o tiro da cobertura apareceu na tela.
- **Próximo:** corrigir 1 e 2 (e o 3 junto do 2) se o usuário pedir, publicar a rev. 62 e repetir o teste.

### Passo anterior — rev. 61 publicada (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — rev. 61 (`0.1.60-phase3-beta`) PUBLICADA, NÃO testada no jogo**
- A pedido do usuário. Traz as 34 skins novas (passo abaixo) e tudo da rev. 60. Protocolo 5, launcher 2.1 sem mudança.
- **Publicado e verificado (assinatura + SHA pelas três URLs públicas):** GitHub `v0.1.60-rev61` (latest; asi `d9e772ea…`, sem IP), Proxmox `beta/v2/` (mesmo asi) e `beta/` (asi `9504500c…`, com relay).
- **Verificado:** builds sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **Próximo:** teste a dois com OS DOIS na rev. 61: o roteiro da rev. 60 (ladeira com cada um ao volante, andar, tiro da cobertura, entrar e sair do carro, escalar, brigar, prédio) mais vestir Isaac Roth e uma gangue nova, e ver se o parceiro enxerga.

### Passo anterior — skins novas (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — 34 skins novas no F4. NÃO publicado, NÃO testado no jogo (entra na rev. 61)**
- O usuário perguntou pela "Jewish Mob". O jogo não tem um grupo de modelos com esse nome (`peds.ide`): entraram `IG_ISAAC` (Isaac Roth, o chefe) e os pedestres `M_Y_HASID_01` e `M_O_HASID_01`.
- Também as máfias irlandesa (3) e albanesa (4) e os outros modelos das gangues que só tinham um. Nos três episódios: IV 71, TLAD 89, TBoGT 89 skins.
- Modelos conferidos no `peds.ide` do jogo base e vozes no `speech.dat`. Isaac e `M_M_GJAM_HI_03` usam voz emprestada (`skin_voices.hpp`).
- Quem estiver em revisão anterior vê a cópia padrão no lugar das skins novas. O menu continua de uma em uma (PageUp/PageDown).
- **Verificado:** build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **Próximo:** publicar a rev. 61 se o usuário pedir. O teste a dois da rev. 60 (abaixo) continua pendente.

### Passo anterior — rev. 60 publicada (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — rev. 60 (`0.1.59-phase3-beta`) PUBLICADA, NÃO testada no jogo**
- A pedido do usuário. Reúne as correções do 1º teste a dois e as do carro (dois passos abaixo). Protocolo 5, launcher 2.1 sem mudança.
- **Publicado e verificado (assinatura + SHA pelas três URLs públicas):** GitHub `v0.1.59-rev60` (latest; asi `623c53c5…`, sem IP), Proxmox `beta/v2/` (mesmo asi) e `beta/` (asi `a81d903d…`, com relay).
- **Verificado:** builds sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **Próximo:** teste a dois (OS DOIS na rev. 60): ladeira com o host e depois com o convidado ao volante, andar, tiro da cobertura, entrar e sair do carro, escalar, brigar, prédio. Ler dos dois lados na timeline: `slope:`, `controls the game had left in it:`, `steering:` e `back in its seat`.

### Passo anterior — carro do parceiro (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — carro do parceiro: rodas e ladeiras. NÃO publicado, NÃO testado no jogo (entra na rev. 60)**
- **Relato do usuário:** no PC do convidado o carro ficava com as rodas travadas, derrapando, e reto nas subidas e descidas. A posição estava certa (0 a 0,8 m), por isso o log da rev. 59 não mostrou.
- **Carro reto (causa achada no código):** o mod grava a velocidade de rotação do carro a cada quadro e, no chão, gravava zero na inclinação. Agora carros seguem a orientação completa do motorista, como as motos (`FollowsDriverTilt`).
- **Rodas travadas (causa provável, não confirmada):** o jogo só entrega o controle ao carro depois de uma verificação que está numa parte protegida do executável; se ela falha, os pedais ficam no último valor (carro estacionado = freio total). Agora o mod grava todo quadro acelerador, freio, freio de mão e direção do parceiro (`ApplyDriverInputs`, `InputsFromPad`, `rage::WriteVehicleControls`; posições achadas por assinatura em `ResolveVehicleControls`).
- **Log novo por carro na timeline:** `slope: copy N deg, driver N deg | orientation off by up to N deg` e `controls the game had left in it: gas, brake, steer, HANDBRAKE, engine, status | braked without the driver braking in N of N frames`. Muitos quadros freados = causa confirmada; nenhum = a causa é outra.
- **Verificado:** build sem avisos, CTest 3×, exe real (inclui os campos novos), 42 pytest, FSD 0.
- **Próximo:** publicar a rev. 60 se o usuário pedir; no teste a dois, dirigir em ladeira nos dois sentidos (host e convidado ao volante), além do que está no passo anterior.

### Passo anterior — correções do 1º teste a dois (Claude, 2026-12-22; também na rev. 60)
**2026-12-22 — Claude (Claude Code) — correções do 1º teste a dois. NÃO publicado, NÃO testado no jogo (a próxima revisão é a 60)**
- **Afastamento a pé:** o mod lia a direção da câmera por `GET_GAME_CAM`/`GET_CAM_ROT`; a tarefa de andar do jogo usa `0x9B6370(câmera, ped)`: câmera de perseguição para o jogador seguido, câmera final da tela para os outros. Agora os dois lados (quem envia e quem reproduz) chamam essa função (`player_peds::ReadWalkCamera`; sem ela, volta à nativa). É a causa mais provável, ainda não confirmada no jogo.
- **Log novo por parceiro na timeline:** `steering: went N deg off its aim ... script camera up to N deg off | back in its seat N times`. Se `went` for alto com a correção, a causa é outra.
- **Tiro na cobertura:** ao mirar/atirar, a cópia sai da cobertura, mira e mostra o tiro; volta 0,7 s depois do último (`partner_rules.hpp`, `CoverHold`).
- **Motorista que saía do carro:** causa NÃO encontrada; se a cópia sai do banco sem o parceiro sair, é recolocada na hora (`its character left seat N by itself; put back.` no `ivcoop.log`). Carro já em movimento (> 2 m/s): entra direto, sem animação.
- **Quedas:** a cópia só cai quando o parceiro cai (`UNLOCK_RAGDOLL` com false trava e também levanta quem está caindo).
- **Não mexido:** vida da cópia mostrada como 200; `IS_VEH_WINDOW_INTACT` que falhou uma vez (protegida, só vidros).
- **Verificado:** build sem avisos, CTest 3×, exe real (inclui `0x9B6370`), 42 pytest, FSD 0. As rodadas da suíte podem correr em paralelo se cada uma tiver `TEMP`/`TMP` próprio (~30 s tudo).
- **Próximo:** publicar a rev. 60 se o usuário pedir e repetir o teste a dois, incluindo escalada, briga, prédio e o convidado dirigindo.

### Passo anterior — 1º teste a dois da rev. 59 lido (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — 1º teste A DOIS da rev. 59 lido (21:22:45–21:25:16, pela Steam, ping ~29 ms): a etapa B FUNCIONA em rede, sem crash; 4 defeitos encontrados, nenhum corrigido ainda**
- **Funcionou:** nos dois PCs `Partner N is game player S, driven by their own controls`; troca de skin durante a sessão recriou o jogador (slot 2); carro com motorista e carona por ~50 s com réplica a 0,0–0,8 m e 0 teleportes; andar mirando a 0,2–1,2 m.
- **Defeito 1 — a pé, o boneco se afasta do caminho (o mais visível):** até 8,0 m no PC do host (21:23:00–02) e 5,9 m no do convidado (21:22:56–58). Não é só atraso: às 21:23:00 o convidado andava a ~2 m/s para oeste e a cópia CORREU para o norte. Causa NÃO provada; suspeita: o yaw de `GET_GAME_CAM`/`GET_CAM_ROT` não ser o que o jogo usa para aquele ped (o host estava roubando um carro nesse momento). Falta log: direção desejada, direção real, yaw lido e pad aplicado por parceiro.
- **Defeito 2 — tiro na cobertura não aparece (provado no código):** em `UpdateRemotePed` o ramo `in_cover` retorna antes da mira e de `ShowRemoteShot`. O convidado atirou da cobertura por mais de 30 s e no host a cópia só ficou abaixada.
- **Defeito 3 — a cópia do motorista sai do carro e entra de novo quando o jogador local aperta ENTER perto/dentro dele (PC do convidado, 3 de 3: 21:23:09, 21:23:13, 21:24:02).** Mecanismo não identificado.
- **Defeito 4 — a cópia do host foi atropelada/derrubada no PC do convidado** (ragdoll às 21:22:58, 21:23:02 com pico de 61,5 m/s ao lado da réplica do carro, e 21:24:37 ao sair do carro).
- **Menores:** vida da cópia fica em 200 (o convidado tinha 173); `IS_VEH_WINDOW_INTACT` falhou às 21:23:02 num carro comum (modelo 0xC703DB5F) e ficou desligada na sessão (só a sincronia dos vidros).
- **Não testado:** escalada, briga e interior com parceiro real; convidado dirigindo com o host de carona.
- **Próximo:** corrigir 1–4 (com o log novo no 1) e repetir o teste a dois.

### Passo anterior — teste da rev. 59 só com o clone (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — teste da rev. 59 lido (11:01–11:02, SÓ com o jogador de teste, sem sessão): sem crash; a etapa B em rede continua SEM teste no jogo**
- **Alt+F4:** nenhum erro no `ivcoop.log`, nenhum relatório novo em `ivcoop_crash.log` (o que existe é da rev. 55) e nenhum evento do Windows às 11:02.
- **Funcionou:** 63 s de clone sem falha do motor e sem recolocação (0 vezes); correu, brigou (`MELEE FIGHT`), entrou no prédio e subiu a escada, com as salas certas; caiu e levantou.
- **Observado:** distância do caminho de 0,1–1 m no prédio, mas 1–2,8 m correndo na rua e até 4,6 m depois de queda/briga (recupera sozinho). ENTER ao sair do carro: não correu mais para outro carro.
- **Não testado:** escalada do clone (o usuário escalou às 11:01:23, antes de criar o clone às 11:01:36), tiro/mira/cobertura, dirigir de verdade (os carros quase não andaram). **Ainda falha:** carona do clone (0 de 3 entradas).
- **Fora do mod:** o Windows registra `GTAIV.exe` caindo no mesmo segundo em que abre (09:32:58, 10:05:53 e outras desde 19/12). Nos dumps o `ivcoop.asi` nem está carregado; a abertura seguinte funciona. Não investigado.
- **Próximo:** teste a dois com a rev. 59 (o launcher do GitHub não tem relay: convidar pela Steam, tecla 8 no F9, ou configurar `relay`) e um teste rápido de escalada com o clone já criado.

### Passo anterior — rev. 59 publicada (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — ETAPA B: o parceiro vira um jogador real do jogo, movido pelos comandos que ele envia. Publicado na rev. 59 (`0.1.58-phase3-beta`), NÃO testado no jogo**
- **Publicado e verificado (assinatura + SHA pelas URLs públicas), a pedido do usuário:** GitHub `v0.1.58-rev59` (latest; asi `de1674f6…`, sem IP), Proxmox `beta/v2/` (mesmo asi) e `beta/` (asi `0cb8e60d…`, com relay). Launcher 2.1 sem mudança.
- **Rede:** pacote novo `PlayerControls` (22, canal 1), ~30 Hz, com os últimos 8 quadros de comandos (cada quadro viaja em vários pacotes; perder um pacote não perde uma tecla). Host retransmite. Versão do protocolo continua 5: quem não envia comandos (revisão antiga) aparece como o boneco de antes. `PlayerSnapshot` continua para arma, mira, vida e veículo.
- **Envio:** `control_history.hpp` (features/player_sync) + `control_codec.hpp` (game): só 30 botões e 10 eixos de andar, lutar e dirigir; celular, câmera, buzina e rádio não vão.
- **Recepção:** `control_playback.hpp` reproduz 120 ms depois, no ritmo de quem enviou; `path_follower.hpp` corrige a posição. Cada parceiro ocupa um slot de jogador 1–3 (`rage_game_bridge.cpp`, `SteerPartner`, `SpawnRemotePed`), com a skin dele.
- **Escalada atrasada (defeito 1 da rev. 58):** o pulo espera (até 0,7 s) o boneco chegar ao ponto onde foi apertado; se ficar pendurado, ele se puxa e, em 2,5 s, é recolocado.
- **Descoberta:** veículos e várias tarefas leem os controles por `CPlayerPed::GetPad` (`0xA2B350`), que para um jogador não local devolvia o controle DO JOGADOR LOCAL. Agora é interceptada (MinHook) e devolve o controle de cada um.
- **Continua por tarefas/eventos (como antes):** mirar e atirar, cobertura, agachar, queda, entrar e sair de carro. Socos do parceiro na cópia não tiram vida do jogador local (só o evento de dano conta).
- **Longe (> 120 m) ou escondido em cena:** o jogador é congelado e segue só a posição. Falha no motor: volta ao boneco de antes.
- **Jogador de teste (F9, `=`):** usa agora o mesmo código da rede, com 1 s de atraso; o ENTER para sair do carro não manda mais o clone correr para outro (defeito 2). O defeito 3 (carona do clone) continua aberto; o parceiro usa os eventos de assento.
- **Log:** a timeline mostra, por parceiro, `real player N by their controls` (distância do caminho, vezes recolocado, espera) ou `pedestrian copy`.
- **Verificado:** build sem avisos, CTest 3×, exe real (inclui `GetPad`), 42 pytest, FSD 0; simulações com perda de 10%, atraso variável, 30/60/144 FPS e escalada 2,7 m atrás; sessão local com 3 jogadores.
- **Próximo:** teste a dois da rev. 59, depois ler `ivcoop.log` e `ivcoop-timeline.log` dos dois (OS DOIS precisam da mesma revisão): andar, escalar, brigar, prédio, carro como motorista e carona, tiro, skin.

### Passo anterior — teste da rev. 58 lido (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — teste da rev. 58 lido: o jogador de teste SEGUE o caminho (portas, escada, outro prédio); 3 defeitos encontrados, nenhum código alterado ainda**
- **Teste (10:06:32–10:08:36, sozinho):** sem erro. Saiu do apartamento pela escada e atravessou o segundo prédio sem teleporte. Distância do ponto de 1 s antes: em geral 0,1–0,8 m dentro do apartamento; cresceu para 2–3 m correndo na rua (ele não corre mais que o jogador local, então nunca recupera).
- **Defeito 1, escalada (10:07:01–07):** chegou ~2,7 m atrasado, recebeu o pulo antes de alcançar o muro, agarrou-se e ficou pendurado ~3 s até ser recolocado (8,2 m). Correção proposta: segurar a reprodução dos controles enquanto ele está atrasado (atraso extra limitado) e recuperar quando o jogador local parar, para as ações acontecerem no lugar certo.
- **Defeito 2, ENTER ao sair do carro (10:07:21, 10:07:56, 10:08:13):** o ENTER do jogador local para SAIR do carro faz o boneco a pé correr para outro carro (10 a 20 m; um teleporte às 10:07:59). Correção: não repassar ENTER quando o jogador local estava em carro e o boneco está a pé.
- **Defeito 3, carona:** só entrou no carro em 1 de 4 vezes (10:08:17); nas outras ficou parado ao lado da porta. Causa não apurada. Correção proposta: dar a tarefa de entrar como passageiro, como já se faz com as réplicas.
- **Próximo:** corrigir os três, publicar se o usuário pedir, e então a etapa B (rede).

### Passo anterior — rev. 58 publicada (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — correção de posição do jogador de teste publicada na rev. 58 (`0.1.57-phase3-beta`), NÃO testada no jogo**
- **Publicado e verificado (assinatura + SHA pelas URLs públicas), a pedido do usuário:** GitHub `v0.1.57-rev58` (latest; asi `3f884eb0…`, sem IP), Proxmox `beta/v2/` (mesmo) e `beta/` legado (`901ee623…`, com relay). Launcher sem mudança (2.1, revisão 3, `ec53489c…`). Arquivos em `dist/github/release-58/` e `dist/proxmox/beta-revision-58/`; notas em `.cache/rev58/notes.md`. Cache do CMake ficou com o relay.
- **Como funciona (`src/game/path_follower.hpp`, código puro):** cada quadro de controles leva junto onde o jogador local estava, a câmera, o estado e o cômodo. 1 s depois o direcional é reapontado para esse ponto (direção no mundo, corrigida pela câmera atual); o jogo continua movendo e animando o boneco. Só mexe no direcional e no SPRINT; os outros botões passam intactos.
- **Teleporte só em último caso:** preso por 1 s a mais de 1 m, ou a mais de 6 m (ou 2,5 m de altura) por 0,7 s; copia direção e cômodo daquele ponto. Nunca durante pulo, escalada, queda, briga, cobertura, natação ou carro, nem em cima do jogador local.
- **Carro:** enquanto o jogador local dirige ou alguém está entrando, o boneco a pé fica parado (as teclas de dirigir o faziam andar, e andar podia cancelar a entrada no carro).
- **Limites:** ele não corre mais que o jogador local, então fica até ~0,8 m atrás; durante brigas não há correção; o limite de 150 m e os 2 minutos continuam.
- **Log:** a timeline ganhou `path:` (distância do ponto de 1 s antes, máximo e quantas vezes foi recolocado); `ivcoop.log` registra cada `put back on my path (stuck|too far)`.
- **Verificado:** simulação a 30/60/144 FPS (desvio lateral < 0,35 m com a câmera girando), build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0. Os sinais do direcional batem com 27 segundos gravados das timelines.
- **Próximo:** o usuário testa a rev. 58 e a IA lê as linhas `path:` da timeline e os `put back on my path` do `ivcoop.log`: porta, escada, escalada, briga e carro. Depois, etapa B: enviar `ControlFrame` pela rede.

### Passo anterior — teste da rev. 57 no apartamento (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — teste da rev. 57 no apartamento lido: DENTRO funciona; a correção de cômodo da rev. 57 tinha um defeito e foi retirada (NÃO publicado, NÃO testado no jogo)**
- **Teste (09:44–09:45):** criado dentro do apartamento, ficou no cômodo certo, visível, e o próprio jogo trocou o cômodo dele ao mudar de sala. Não saiu com o usuário: ficou preso no apartamento, porque o caminho dele é deslocado. Criado dentro de um segundo prédio (interior 76547, 09:45:03), também funcionou.
- **Defeito da rev. 57:** às 09:44:57 ele estava na calçada e foi marcado como dentro do prédio. `GET_INTERIOR_AT_COORDS` cobre a caixa inteira do prédio, com a calçada. A marcação periódica foi removida; ficou só a cópia do cômodo na criação (se ele nascer do outro lado da parede, ainda pode errar).
- **Sumiço da rev. 56, explicação mais provável:** ele NÃO entrou. Às 09:08:17 parou em (573.5, 1404.1), na parede ao lado da porta desse mesmo prédio, enquanto o usuário entrava e o atravessava. Não era cômodo, era posição.
- **Conclusão:** repetir só as teclas não basta; falta correção de posição.
- **Verificado:** build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **Próximo:** correção de posição do jogador de teste (seguir o caminho do usuário 1 s atrás, sem cortar as animações), que é a base da etapa B pela rede.

### Passo anterior — 1º teste da rev. 57 (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — 1º teste da rev. 57 lido: sem erro, animações OK, os dois andaram JUNTOS no mesmo carro; o interior NÃO foi testado (ninguém entrou)**
- **Teste (09:26–09:29, sozinho):** o usuário começou dentro do apartamento (interiores 78083/77827), saiu pela porta perto de (596, 1401) e só então criou o jogador de teste, na rua. Nenhum dos dois entrou em prédio depois ("não consegui entrar"). O jogador de teste ficou `visible` o tempo todo e saiu no fim dos 2 minutos.
- **Novo:** às 09:27:43 ele entrou no carro em que o usuário estava; andaram juntos até 09:28:01 e os dois saíram. Também pulou, escalou e brigou. Nenhum erro no `ivcoop.log`.
- `GET_INTERIOR_AT_COORDS` dá o interior também na calçada em frente à porta (cômodo 0 é normal ali).
- **Próximo:** o usuário vai repetir criando-o já DENTRO do prédio; ler `place:` e as trocas de cômodo. Depois, etapa B.

### Passo anterior — rev. 57 publicada (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — feedback da rev. 56: "funcionou normal", mas o jogador de teste SUMIU num local interno (prédio). Correção publicada na rev. 57 (`0.1.56-phase3-beta`), NÃO testada no jogo**
- **Publicado e verificado (assinatura + SHA pelas URLs públicas), a pedido do usuário:** GitHub `v0.1.56-rev57` (latest; asi `6b9770db…`, sem IP), Proxmox `beta/v2/` (mesmo) e `beta/` legado (`9a1e5448…`, com relay). Launcher sem mudança (2.1, revisão 3, `ec53489c…`). Arquivos em `dist/github/release-57/` e `dist/proxmox/beta-revision-57/`; notas em `.cache/rev57/notes.md`. Cache do CMake ficou com o relay.
- **Feedback do usuário:** funcionou normal; sumiu ao entrar em um prédio; o usuário caiu de um lugar alto; os socos eram dele, testando num pedestre.
- **Causa provável, não provada:** o jogo só desenha um personagem dentro de um prédio pelo cômodo em que ele está marcado, e o mod nunca marcava o jogador de teste. O log da rev. 56 não gravava o cômodo. Outra explicação possível: o fim dos 2 minutos (09:11:37) ou o limite de 150 m (09:09:14), que também o removem.
- **Mudança (`rage_game_bridge.cpp`):** ao criar, copia o cômodo do jogador local, se estiverem no mesmo interior; depois, se ficar 300 ms no mesmo interior sem cômodo, é posto no cômodo do jogador local (`SET_ROOM_FOR_CHAR_BY_KEY`). Só cobre o caso em que os dois estão no mesmo interior.
- **Log:** `ivcoop-timeline.log` ganhou a linha `place:` (dentro/fora, cômodo, visível, na tela) para cada personagem; `ivcoop.log` registra cada troca de cômodo do jogador de teste.
- **Verificado:** build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- **A conferir:** as réplicas dos parceiros também nunca recebem cômodo; podem ter o mesmo defeito.
- **Próximo:** o usuário testa a rev. 57 num prédio; a IA lê as linhas `place:` da timeline e as trocas de cômodo no `ivcoop.log`; depois, etapa B.

### Passo anterior — leitura do teste da rev. 56 (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — teste da rev. 56 lido: sem crash; o jogador de teste ESCALA, BRIGA, ENTRA em carro, SAI e DIRIGE**
- **Teste (09:06–09:11, sozinho, duas criações):** nenhuma falha no `ivcoop.log`. Escalou às 09:09:50, 09:10:07, :11 e :13; caiu, virou ragdoll e levantou (09:10:15–17); entrou em carro às 09:10:38 e saiu às :44; brigou de 09:10:53 a 09:11:17; entrou às 09:11:32 no carro que o usuário acabara de deixar e o moveu até o fim dos 2 minutos.
- **Visto no log, ainda sem causa provada:** ele se afasta do caminho do usuário (as teclas são as mesmas, mas a posição e os obstáculos são outros); às 09:10:23–26 começou a tirar alguém do carro e desistiu (coincide com a tecla de andar repetida); às 09:11:18–21 recebeu ENTER perto do carro e não entrou; perdeu vida na briga (183 → 164) sem o log dizer quem bateu.
- O grupo do jogador era suspeita para o crash da rev. 55; o crash não voltou, mas isso não prova a causa sozinho.
- **Próximo:** ouvir o feedback do usuário sobre a lista enviada; depois, etapa B: um jogador real por parceiro, controles pela rede com correção de posição e a direção da câmera do parceiro.

### Passo anterior — rev. 56 (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — teste da rev. 55: o jogador de teste ANDA, CORRE e PULA; o jogo fechou quando ele foi entrar num carro. Correções publicadas na rev. 56 (`0.1.55-phase3-beta`), NÃO testadas no jogo**
- **Publicado e verificado (assinatura + SHA pelas URLs públicas), a pedido do usuário:** GitHub `v0.1.55-rev56` (latest; asi `d9b8d687…`, sem IP), Proxmox `beta/v2/` (mesmo) e `beta/` legado (`8d76a404…`, com relay). Launcher sem mudança (2.1, revisão 3, `ec53489c…`). Arquivos em `dist/github/release-56/` e `dist/proxmox/beta-revision-56/`; notas em `.cache/rev56/notes.md`. Cache do CMake ficou com o relay.
- **Teste (08:46–08:47, sozinho):** a tarefa padrão funcionou: ele repetiu andar, correr e pular 1 s depois. **Não escalou** nenhuma das 3 vezes em que o jogador local escalou (ele estava em outro lugar, sem o mesmo muro na frente; não conclusivo). Briga não foi testada.
- **Crash:** (1) `ProcessInput` do jogador de teste falhou (`0xC0000005`, contido pela guarda) por volta do primeiro quadro em que recebeu ENTER; o local exato não era gravado; (2) milissegundos depois de removê-lo, o jogo caiu em `GTAIV.exe+0x6B6DCC`: código do desenho dos componentes do ped (objeto em `ped+0xE98`, só de jogador), provavelmente ainda em uso quando o ped foi apagado.
- **Mudanças:**
  1. `create_group` (`0xA2D490`, por padrão de bytes, único): cria o grupo do jogador, que o jogo pula para "cópias de rede". O caminho de entrar em carro consulta o grupo sem checar (`0xD32320 → 0xCA3820 → 0xCAACF0 → 0xD8C020`). **Suspeita, não prova:** a leitura com grupo -1 não falha sozinha com certeza.
  2. Remoção segura: o boneco é escondido e só apagado 500 ms depois (`EndTestPlayer` / `DeleteTestPlayer`).
  3. `src/common/logging/fault_info.hpp`: toda falha contida e todo crash agora gravam endereço, leitura/escrita, thread, registradores e a cadeia de chamadas (`+offset` dentro do `GTAIV.exe`). Linha: `Player peds: fault at +…`. Se cair de novo, essa linha dá o ponto exato.
- **Verificado:** build sem avisos, CTest 100% (3×, com teste novo do relatório de falha), conferência no exe real, 42 pytest, FSD 0.
- **Próximo:** o usuário testa a rev. 56 e a IA lê os logs (`ivcoop.log`, `ivcoop-timeline.log`, `ivcoop_crash.log`): primeiro escalar e brigar, e entrar em carro por último.

### Passo anterior — rev. 55 (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — correção do jogador de teste (tarefa padrão + distância); publicada na rev. 55 (`0.1.54-phase3-beta`), NÃO testada no jogo**
- **Publicado e verificado (assinatura + SHA pelas URLs públicas), a pedido do usuário:** GitHub `v0.1.54-rev55` (latest; asi `4da659da…`, sem IP), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`62111f04…`, com relay). **Launcher sem mudança** (2.1, revisão 3, `ec53489c…`): o usuário pediu para não fazer outro; o que ele tem atualiza o mod sozinho. Arquivos em `dist/github/release-55/` e `dist/proxmox/beta-revision-55/`; notas em `.cache/rev55/notes.md`. Cache do CMake ficou com o relay.
- **O usuário confirmou** ("Foi exatamente isso") o relato segundo a segundo do teste da rev. 54: a linha do tempo é confiável.
- **Tarefa padrão:** `player_peds::Create` agora termina como o `CREATE_PLAYER` do jogo: pega a tarefa padrão do ped e a entrega com prioridade 4 (`assign_task`, `task_source_offset`, `default_task_slot`, `intelligence_offset`, `task_manager_offset` em `PlayerAddresses`, lidos por padrão de bytes). O próprio jogo usa o mesmo caminho para todo ped de jogador (`0x9E4F74`). Log esperado: `Player peds: default on-foot task assigned.`
- **Falha no meio da criação:** o jogador pela metade é removido (antes ficaria no mundo lendo os controles locais).
- **Distância:** o jogador de teste é removido a mais de 150 m do jogador local (caía pelo chão a ~268 m). Na etapa B, parceiro longe precisa de outra solução (congelar ou usar a posição da rede).
- **Verificado:** build sem avisos, CTest 100% (3×), conferência contra o `GTAIV.exe` real, 42 pytest, FSD 0.
- **Próximo:** o usuário repete o teste com a rev. 55 e a IA lê `ivcoop-timeline.log`: ele anda, corre, pula, escala, briga, entra em carro?

### Passo anterior — leitura do teste da rev. 54 (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — leitura do teste da rev. 54 (`ivcoop.log` + `ivcoop-timeline.log`, sozinho, 08:18–08:22): o jogador de teste nasce e recebe os controles, mas não obedece; causa provável achada, sem mudança de código**
- **Funcionou:** endereços, gancho, criação (2×), remoção (por tecla e pelos 2 min), nenhuma falha do motor; a linha do tempo gravou os segundos do teste; ~60 quadros/s.
- **Não funcionou:** o jogo leu a entrada do jogador de teste ~60×/s com os controles certos (1 s depois), e ele ficou `standing` o tempo todo: não andou, pulou, escalou, entrou em carro nem brigou. O único deslocamento (08:19:31–32, ~9 m, até 8,5 m/s) não combina com os controles; provável empurrão de um carro.
- **Causa provável (análise estática, a confirmar no jogo):** depois do `PlacePlayer`, a implementação do `CREATE_PLAYER` do jogo (`0xBB548E`) pega a tarefa padrão do ped (`[ped+0xA80]`, vtable `+0x1C`) e a entrega ao gerenciador de tarefas (`[ped+0x224]+0x44`, `0xB81480(tarefa, 4, 0)`); depois põe a vida em 200 (vtable `+0xF4`). O nosso `Create` **pula isso**: sem a tarefa "a pé", ninguém transforma controle em movimento. O IV-Network também dá `CTaskComplexPlayerOnFoot` ao criar.
- **Queda pelo chão (a partir de 08:19:59):** começou com o jogador local a ~268 m, de carro; caía até z ≈ −95 e voltava a z ≈ 11, em ciclo de ~9 s. Provável: a colisão do chão é descarregada longe do jogador local. Correção proposta: congelar/remover o jogador de teste quando ele estiver longe.
- **Falta:** o usuário confirmar se o relato segundo a segundo bate com o que ele viu; depois corrigir a tarefa padrão e a queda, e testar de novo.

### Passo anterior — rev. 54 (Claude, 2026-12-22)
**2026-12-22 — Claude (Claude Code) — protótipo etapa A (jogador de teste como player ped real) + log de linha do tempo segundo a segundo, publicados na rev. 54 (`0.1.53-phase3-beta`)**
- **Publicado e verificado (assinatura + SHA pelas URLs públicas), a pedido do usuário ("Publicar rev. 54"):** GitHub `v0.1.53-rev54` (latest; asi `c0cbff71…`, sem IP; launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`2f914c33…`, com relay). Arquivos em `dist/github/release-54/` e `dist/proxmox/beta-revision-54/`; notas em `.cache/rev54/notes.md`. Cache do CMake ficou com o relay.
- **Pedidos do usuário:** "Começar protótipo" (depois da investigação em `src/game/signatures/RESEARCH_player_peds_ce_1_2_0_59.md`) e, no meio, "Crie um log onde você consiga mapear tudo, segundo a segundo, e depois me pergunte se foi exatamente isso que aconteceu pra mim".
- **Protótipo (etapa A, local, sem sessão):** F9 → `=` cria o **jogador de teste**: jogador 1 da tabela de jogadores do jogo, com `CPlayerPed` de verdade criado pelo caminho do próprio jogo (`CreatePlayer` com dados `{1,1}`, `SetupIntelligence(2)`, `PlacePlayer`), 2 m à direita. Ele **repete os controles do jogador local 1 s depois** (`DelayedPadStream`, quadro a quadro, sem pular toques). Os controles entram pela troca de contexto do IV-Network: gancho na vtable do `CPlayerPed` (`+0x74`, `ProcessInput`); para o ped do teste, o pad global recebe os 187 valores (atual/anterior) e o `g_players[local]` aponta para o `CPlayerInfo` do teste durante a chamada, e os dois voltam depois (também em falha, SEH). Some sozinho depois de 2 min, ao carregar jogo/episódio ou se o jogo o remover. **Não salvar o jogo com ele existindo.**
  - Arquivos: `src/game/player_peds.{hpp,cpp}` (criação, remoção, gancho), `src/game/player_pad.hpp` (leitura/escrita do pad e fila com atraso), `ResolvePlayerAddresses` / `ResolvePlayerInput` em `src/game/signatures/ce_1_2_0_59.{hpp,cpp}` (padrões de bytes conferidos; nada de offset solto). O experimento antigo do `CREATE_PLAYER` (rev. 33) foi **removido** (parceiros voltam a ser sempre NPCs; `menu.player_peds` trocado por `menu.test_player*`).
  - Teste opcional contra o executável real: `IVCOOP_GTAIV_EXE=<caminho do GTAIV.exe>` faz o `ivcoop_tests` mapear o exe como dados, aplicar as relocações e conferir todos os endereços da pesquisa (passou neste PC).
- **Log de linha do tempo:** `ivcoop-timeline.log` ao lado do `ivcoop.log` (o anterior vira `ivcoop-timeline.previous.log`; teto de 64 MB). Um bloco por segundo: quadros (mais rápido/mais lento), sessão (jogadores, ping, snapshots recebidos), estado do jogo (episódio, missão, controle, procurado, câmera, menu de pausa), **eu** (posição, rumo, velocidade, tudo o que fez no segundo: correr, no ar, ESCALANDO, briga corpo a corpo, ragdoll, levantando, cobertura, agachado, nadando, atirando, roubando carro, em veículo), **controles apertados** (botão com quadros segurados, eixos fora do centro), **jogador de teste** (o mesmo + controles que recebeu e quantas vezes o jogo leu a entrada dele), **cada parceiro** (cópia neste PC × o que ele mandou, distância agora e máxima no segundo) e **cada carro de parceiro** (cópia × motorista, distância, teleportes). Código: `src/common/logging/timeline.{hpp,cpp}`, `src/game/timeline_record.hpp`, `IGameBridge::TakeTimelineSecond`, `CoopRuntime::TickTimeline`.
  - Nativas novas (229 no total; hashes do `ScriptFunctions.h` do IV-Network, conferidas no registro do exe 1.2.0.59 e com 1 argumento, retorno bool): `IS_PED_CLIMBING`, `IS_CHAR_IN_MELEE_COMBAT`, `IS_CHAR_GETTING_UP`, `IS_CHAR_INJURED`, `IS_PED_JACKING`; mais `GET_POSITION_OF_ANALOGUE_STICKS` (usada só para achar o pad).
- **Achado:** o protocolo tem a flag `Climbing`, mas `ReadLocalPlayerSnapshot` **nunca a liga**: a escalada do parceiro nunca é enviada (uma das causas de "não escala"). Não corrigido: a linha do tempo vai mostrar e o caminho do player ped real substitui isso.
- **Verificado:** build sem avisos, CTest 100% (3×), teste contra o exe real, 42 pytest, FSD 0. **Não testado no jogo** (nem o jogador de teste nem a linha do tempo).
- **Próximo:** o usuário joga, manda `ivcoop.log` + `ivcoop-timeline.log`, a IA reconstrói o que aconteceu segundo a segundo e **pergunta ao usuário se foi exatamente isso**.

### Passo anterior — rev. 45 (Claude, 2026-12-21)
**2026-12-21 — Claude (Claude Code) — rev. 45 publicada (`0.1.44-phase3-beta`): moto, cutscenes e veículos extras nas missões**
- **Publicado e verificado (assinatura + SHA pelas URLs públicas):** GitHub `v0.1.44-rev45` (latest; asi `34519a99…`, launcher-3 zip `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos arquivos) e `beta/` legado (asi com relay, `a4053e2b…`). Marcadores `IVCOOP_BUILD:0.1.44-phase3-beta:rev45` conferidos; a asi v2 não contém IP. Arquivos em `dist/github/release-45/` e `dist/proxmox/beta-revision-45/`; notas em `.cache/rev45/notes.md`.
- **Relato do usuário (teste TLAD, rev. 44, host neste PC):** launcher 2.1 abriu e se atualizou certo; a moto fica deslizando de lado; as cutscenes não começam direito (em IV, TLAD e TBoGT); pedido: missões devem gerar veículos extras (moto: 2, carro: 1), para quando a missão ocupa os assentos com um NPC.
- **Log do host:** `Engine pool listing ready` (pools funcionam), três `Traffic vehicle handed to player 2` (entrega de carro do tráfego funciona); o host foi **passageiro na moto do convidado** (a moto que deslizava era a réplica); em `billy1` nenhuma cutscene detectada, `Mission started: bringing far partners` 1,5 s após a flag e três `Pulling partners` (o Y do host puxando o convidado em vez de votar); `Hand-over of traffic car 3138 refused: mission car` (a moto da missão).
- **Causas e correções:**
  1. **Moto:** no chão a réplica só seguia o rumo (inclinação deixada à suspensão) e ganhava a tarefa de IA da rev. 43. Nova classe `VehicleClass::Bike` (`IS_THIS_MODEL_A_BIKE`): no chão segue a orientação completa do piloto (`FollowsDriverTilt`), sem IA (`DrivesReplicaWithAi`); continua "no chão" para altura/teleporte.
  2. **Cutscenes:** cutscenes in-engine (câmera de script) não aparecem em `GET_CUTSCENE_TIME`, e a cutscene real só começa segundos depois da flag da missão (fade + carregamento): o puxão automático colocava o convidado dentro da cutscene. Agora, em missão, **controle do jogador desligado** (`IS_PLAYER_CONTROL_ON`, histerese 0,5 s / 1 s) também conta como cutscene (parceiros escondidos, convidado protegido, Y vota). O puxão automático e os veículos extras só depois de 2 s com controle ligado.
  3. **Veículos extras** (`ProvideMissionVehicles`, host, 1×/s em missão jogável com parceiros): fonte = veículo de missão em que o host está (motorista) ou vazio a ≤ 25 m; copia o modelo ao lado (direita, esquerda, atrás; senão nós de rua a ≤ 30 m; `IS_AREA_OCCUPIED` + chão): **moto 2, carro 1** (`MissionExtrasFor`); até 2 fontes e 4 extras por missão; helicóptero/barco não. Os extras são liberados para a entrega ao convidado (exceção ao "mission car") e só são soltos (`MARK_CAR_AS_NO_LONGER_NEEDED`) no fim da missão (`ReleaseMissionVehicles`) ou quando o convidado sai depois disso. Log: `Mission vehicle found: N spare …`.
- **216 nativas** (+ `GET_CAR_HEADING`, `GET_NTH_CLOSEST_CAR_NODE_WITH_HEADING`, `GET_OFFSET_FROM_CAR_IN_WORLD_COORDS`, `IS_AREA_OCCUPIED`, `SET_CAR_HEADING`, `SET_CAR_ON_GROUND_PROPERLY`, do catálogo SC-CL).
- **Verificado:** build sem avisos, CTest 100% (testes novos: inclinação da moto, cena com controle desligado = cutscene para os dois, extras pedidos/liberados), 42 pytest, FSD 0. **Não testado no jogo.**
- **Não confirmado:** parâmetros booleanos de `IS_AREA_OCCUPIED` (padrões do catálogo); se algum trecho jogável de missão desliga o controle (seria tratado como cutscene); a cutscene **não** aparece na tela do convidado (só o host roda a missão; exigiria interceptar o nome da cutscene).
- **Visto no log, não mexido:** a tecla `=` (experimento `CREATE_PLAYER`) disparou ~14 vezes em 3 s e a nativa `0x335E3951` falhou; o experimento continua desligado por padrão.

### Passo anterior — rev. 44 (Claude, 2026-12-21)
**2026-12-21 — Claude (Claude Code) — rev. 44 publicada: launcher 2.1 (revisão 3) sem o falso positivo do antivírus**
- **Pedido do usuário:** "Publicar rev. 44" (depois do diagnóstico abaixo).
- `LAUNCHER_REVISION = 3`, `LAUNCHER_VERSION = "2.1"`. Pacotes gerados com o PyInstaller 6.22.3 do venv `.cache/pyi-venv` (bootloader compilado localmente), com recurso de versão (2.1.3) e sem UPX. **Os dois pacotes (público e privado) passaram no Windows Defender** (assinaturas 1.467.105.0). O público não contém nenhum IP (conferido arquivo por arquivo).
- **Rev. 44** (`0.1.43-phase3-beta`, mesmo código do mod da rev. 43, protocolo 5):
  - **GitHub:** release `v0.1.43-rev44` (`--latest`): `.asi` sem relay (SHA `17038b6f…`), `ivcoop-launcher-3-ec53489c….zip`, `latest.json` v2 com `launcher` revisão 3.
  - **Proxmox:** `beta/` (`.asi` com relay, SHA `da3bcab7…`), espelho `beta/v2/` (com o zip do launcher 3) e pacote privado `beta/ivcoop-launcher-2.1.zip` (feeds, CA e relay; fora da web, 404 de propósito; cópia local em `dist/proxmox/ivcoop-launcher-2.1.zip`).
  - **Verificado pela URL pública** nos três feeds (assinatura e SHA do `.asi` e do zip), e que um launcher de revisão 2 recebe a auto-atualização para a 3 pelos dois feeds v2 (a revisão 3 não recebe nada).
- **Não verificado:** o launcher 2.1 aberto de verdade e a auto-atualização real 2.0 → 2.1 num PC; outros antivírus. Quem teve o 2.0 apagado pelo antivírus precisa baixar o zip do launcher 3 de novo.
- Cache do CMake ficou com o relay (build do canal antigo).

### Passo anterior — falso positivo do antivírus (Claude, 2026-12-21)
**2026-12-21 — Claude (Claude Code) — antivírus acusa o launcher 2.0 do GitHub: falso positivo confirmado, pacote corrigido gerado localmente (NÃO publicado)**
- **Relato do usuário:** o antivírus acusa trojan no launcher baixado do GitHub.
- **Verificado:** o zip da release é idêntico ao gerado aqui (SHA `8c320603…`). O Windows Defender deste PC acusa `IV-COOP.exe` como `Trojan:Win32/Wacatac.B!ml` (`!ml` = heurística de aprendizado de máquina) e o apaga ao extrair. Conferência do conteúdo: seção `.text` idêntica ao bootloader oficial `runw.exe` do PyInstaller 6.22.3; os 5 módulos `ivcoop_*` iguais ao código-fonte (só a ordem de um `frozenset`, que é aleatória, difere); nenhum módulo fora da biblioteca padrão e das dependências declaradas. **Conclusão: falso positivo** (executável PyInstaller sem assinatura, sem recurso de versão, que baixa e troca arquivos).
- **Correção:** `tools/build_launcher.py` agora grava o recurso de versão do Windows e usa `--noupx`; o pacote deve ser gerado com o PyInstaller 6.22.3 com bootloader compilado localmente (venv `.cache/pyi-venv`, passo a passo em `docs/AUTOUPDATE.md`). Pacote de teste `.cache/av-test/ivcoop-launcher-test.zip` (config pública): **o Defender não acusa nada**. 42 pytest, FSD ok.
- **Não feito:** publicar o launcher novo (exige subir `LAUNCHER_REVISION` para 3, gerar os pacotes público e privado e publicar uma revisão; aguardando o usuário); assinatura Authenticode (custo, decisão do usuário); envio do falso positivo à Microsoft (o usuário pode fazer em https://www.microsoft.com/wdsi/filesubmission). Não testado em outros antivírus nem o launcher novo aberto de verdade.

### Passo anterior — rev. 43 (Claude, 2026-12-21)
**2026-12-21 — Claude (Claude Code) — rev. 43 publicada: correções do teste no jogo da rev. 42 (convidado dirigindo, roda travada, mira no carro, NPCs/polícia)**
- **Publicada rev. 43** (`0.1.42-phase3-beta`, protocolo 5, compatível com 38–42) a pedido do usuário ("Publicar rev. 43"):
  - **GitHub:** release `v0.1.42-rev43` (`--latest`), `.asi` sem relay (SHA `ab012a7e…`, sem IP, conferido), launcher 2.0 público reaproveitado da rev. 42 (revisão 2), `latest.json` canal v2. Commits enviados ao `main`.
  - **Proxmox:** `beta/` (canal antigo, `.asi` com relay, SHA `a46fe83e…`) e espelho `beta/v2/`. **Verificados pela URL pública** (assinatura + SHA do `.asi` e do zip) com o código do launcher, nos três feeds. O roteador já encaminha para o endereço novo do CT103.
  - **Caddy do CT103 alterado:** o espelho `beta/v2/` da rev. 42 dava 404 (o `ivcoop-feed.caddy` só liberava `latest.json` e `ivcoop-*.asi` na raiz de `beta/`). Liberados `/v2/latest.json`, `/v2/ivcoop-*.asi` e `/v2/ivcoop-launcher-*.zip` (cópia anterior em `/etc/ivcoop-updates/ivcoop-feed.caddy.before-v2-mirror`). O zip privado `beta/ivcoop-launcher-2.0.zip` continua bloqueado de propósito (vai pelo dono).
  - Artefatos: `dist/github/release-43/`, `dist/proxmox/beta-revision-43/`, espelho local em `dist/proxmox/feed/` (e `feed/v2/`).
  - **Cache do CMake** ficou com o relay (build do canal antigo). Para a build pública, reconfigure com `-DIVCOOP_DEFAULT_RELAY=`.
- **Relato do usuário (teste host + 1 convidado, rev. 42):** (1) no carro, não se vê o parceiro mirando; (2) o carro fica com barulho de roda travada/derrapando; (3) NPCs e polícia não batem com o host; (4) o convidado não consegue dirigir carro do tráfego: o jogo não deixa entrar e o carro some para o host.
- **Evidência:** só o `ivcoop.log` do host (este PC). Relay funcionou (o roteador já encaminha para o CT103). Linhas `Traffic vehicle entry rejected: world id N could not be matched` repetidas; `tracking … 24 vehicles` o tempo todo (teto cheio); `Native 0x1D0B131A faulted` (`IS_VEH_WINDOW_INTACT`).
- **Causas e correções:**
  1. **Convidado dirigindo:** o convidado só reivindicava o carro do tráfego **depois** de sentado; no host o carro seguia andando com o NPC durante os 2–4 s da animação de entrar/roubar e já estava longe (> 18 m) → recusado → convidado expulso. Agora o convidado envia `Entering` (assento 0) assim que começa a entrar pela porta do motorista (tecla de entrar; `IGameBridge::LocalWorldVehicleEntry`), sem `Exited` enquanto ainda entra; o host entrega o carro na hora (o NPC desce lá também). Tolerância de distância 18 → 30 m e o host agora registra o motivo exato da recusa (`Hand-over of traffic car N refused: …`).
  2. **Roda travada:** a réplica era empurrada pela física com o motorista parado (freio puxado) → pneus arrastando. Agora o motorista da réplica (parceiro e tráfego espelhado) recebe `TASK_CAR_MISSION_COORS_TARGET` (missão 4, velocidade do remetente, alvo 2 s à frente, renovado a cada 1 s); parado (< 1 m/s) volta a sentar. Não roda enquanto o parceiro faz drive-by.
  3. **Mira no carro:** o remetente agora marca `DriveBy` também com mira segurada/atirando no carro (`IS_PED_DOING_DRIVEBY` pode não valer para o jogador). A réplica recebe a arma **com munição** (a IA recusa drive-by com a arma vazia) e `TASK_DRIVE_BY` com taxa de tiro 0 (só mira).
  4. **NPCs/polícia:** o host achava entidades por buscas aleatórias e parava em 24 carros/40 peds, sem trocar os distantes pelos próximos. Agora lista os pools do motor (`rage::ListPoolHandles`, layout do `CPool` em `signatures/ce_1_2_0_59.hpp`, conferido em tempo de execução contra `CPool::GetAt` com um handle conhecido; falha → volta às buscas antigas), a cada 400 ms, e mantém os mais próximos dos jogadores (polícia e sirene primeiro, ocupantes junto com o carro, histerese de 15 m). Tetos 32 carros/48 peds; cada convidado continua recebendo os 64 mais próximos (protocolo 5 inalterado).
  5. **`IS_VEH_WINDOW_INTACT`:** não é chamada em motos/barcos/helicópteros.
- **210 nativas** (+ `IS_THIS_MODEL_A_BIKE` 0x57F46B33, `TASK_CAR_MISSION_COORS_TARGET` 0x36D51DDF, conferidas no catálogo SC-CL `natives32.h`).
- **Verificado:** build Win32 sem avisos, CTest 100% (teste novo: reivindicação durante a entrada chega ao host e ao observador, sem `Exited`), 42 pytest, FSD 0. **Nada testado no jogo.**
- **Não confirmado (testar no jogo):** layout do `CPool` (o log deve mostrar `Engine pool listing ready`; se mostrar `disabled`, voltou às buscas); se a taxa 0 do `TASK_DRIVE_BY` realmente impede o tiro da réplica (se sair bala, ela dá dano em dobro); se a tarefa de dirigir acaba com o chiado sem fazer a réplica tremer.

### Passo anterior — rev. 42 (Claude, 2026-12-20)
**2026-12-20 — Claude (Claude Code) — rev. 42: launcher 2.0 com auto-atualização, GitHub Releases sem IP — PROXMOX FORA DO AR (IP do CT103 mudou)**
- **Pedido do usuário:** migrar o auto-update para o GitHub, mantendo o Proxmox para quem usa o launcher antigo; no GitHub nada com IP.
- **Fato descoberto:** o launcher 1.x **não** se atualiza sozinho (só troca o `.asi`); quem o usa precisa baixar o 2.0 uma vez. O `.asi` do canal antigo avisa no jogo.
- **Feito** (detalhes e passo a passo em `docs/AUTOUPDATE.md`, seção "Launcher 2.0"):
  - `.asi` lê o relay de `plugins/ivcoop-launcher.txt` (gravado pelo launcher); ordem `IVCOOP_RELAY` → launcher → valor da build. Sem esse arquivo e com relay embutido (canal antigo), mostra por ~30 s o aviso `app.launcher_outdated`.
  - Launcher 2.0 (`LAUNCHER_REVISION = 2`): vários feeds (GitHub primeiro, espelho `beta/v2/` com CA própria de reserva), `relay` no `update.local.json`, auto-atualização pelo campo `launcher` do manifesto (`src/installer/ivcoop_selfupdate.py`; preserva config, CA e chave locais).
  - Manifesto: campos opcionais `channel` e `launcher` (o 1.x ignora). Troca de canal aceita a mesma revisão com conteúdo diferente.
  - `publish_update.py`: `--channel`, `--launcher-zip/--launcher-revision/--launcher-version`. `build_launcher.py`: CA opcional (pacote público sem CA).
  - 7 testes novos (feeds, relay, canais, pacote do launcher, extração segura, cópia que preserva a config).
- **Publicado (rev. 42, `0.1.41-phase3-beta`):**
  - **GitHub:** release `v0.1.41-rev42` (`.asi` sem relay, launcher 2.0 público, `latest.json` canal v2). **Verificado** de ponta a ponta pelo código do launcher (assinatura, SHA do `.asi` e do zip). Conferido que nenhum arquivo público contém o IP.
  - **Proxmox:** `beta/` (canal antigo, `.asi` com relay), `beta/v2/` (cópia do GitHub) e `beta/ivcoop-launcher-2.0.zip` (pacote privado com os dois feeds, CA e relay; é o que o dono manda aos jogadores). Arquivos enviados, mas **não verificados pela URL pública** porque o servidor está inacessível (abaixo).
- **PROBLEMA ABERTO:** o CT103 está em `ip=dhcp` e recebeu outro endereço na LAN; o roteador continua encaminhando UDP 7788 e TCP 18080/18443 para o endereço antigo (`<IP_CT103>`). Resultado: **feed do Proxmox e relay fora do ar para todos** (não foi causado pela rev. 42). Correção proposta, aguardando autorização do usuário: fixar o CT103 no endereço antigo (que está livre) com `pct set 103 -net0 ...,ip=<IP_CT103>/24,gw=<GATEWAY_LAN>`. Depois disso, verificar `beta/`, `beta/v2/` e o zip privado pela URL pública.
- **Cache do CMake:** ficou com `IVCOOP_DEFAULT_RELAY` vazio (build pública). Para o canal antigo, reconfigure com o relay.
- **Não verificado:** auto-atualização real do executável empacotado (só testes com o código); aviso no jogo; nada testado no jogo.

### Passo anterior — rev. 41 (Claude, 2026-12-20)
**2026-12-20 — Claude (Claude Code) — rev. 41: barcos e helicópteros + README em inglês**
- **Pedidos do usuário:** "Barcos e helicópteros" e "coloque em inglês o README que está no GitHub".
- **Sem mudar o protocolo** (compatível com as revs. 38–40): quem recebe classifica o veículo pelo modelo (`IS_THIS_MODEL_A_HELI`/`IS_THIS_MODEL_A_BOAT`, cache por modelo em `ClassOfVehicle`).
- **Helicóptero:**
  - quem pilota envia "no ar" também quando alguma roda/esqui sai do chão (`IS_VEHICLE_ON_ALL_WHEELS`), porque pairar talvez não conte para `IS_CAR_IN_AIR_PROPER`;
  - réplica no ar: altura e inclinação seguem o piloto por inteiro (modo "no ar" do blend), e a hélice fica girando (`SET_HELI_FORCE_ENGINE_ON` + `SET_HELI_BLADES_FULL_SPEED`); pousado, volta a ser tratado como carro e o motor é liberado;
  - a câmera cinematográfica de salto compartilhada não é mais disparada por helicóptero (só veículos de chão).
- **Barco:** a água cuida da altura e da inclinação (nunca segue a altura do motorista); só posição horizontal, velocidade e rumo são corrigidos. Reposicionamento grande sem "colocar no chão" (não afunda até o fundo). Réplica parada sem motorista é ancorada (`ANCHOR_BOAT`, histerese 0,5/1,0 m/s).
- **Também vale para o tráfego espelhado** (helicóptero da polícia, barcos do host), porque usa o mesmo `DriveReplicaCar`.
- **Regras puras testáveis** em `replica_motion.hpp` (`VehicleClass`, `FollowsDriverHeight`, `PlaceOnGround`, `AnchorReplicaBoat`) com testes em `TestVehicleBlend`.
- **208 nativas** (+ `ANCHOR_BOAT`, `IS_THIS_MODEL_A_BOAT`, `IS_THIS_MODEL_A_HELI`, `IS_VEHICLE_ON_ALL_WHEELS`, `SET_HELI_BLADES_FULL_SPEED`, `SET_HELI_FORCE_ENGINE_ON`, conferidas no catálogo SC-CL).
- **README:** `README.md` agora em inglês (para o GitHub); o original em português ficou em `README.pt-BR.md`, com links entre os dois.
- **Verificado:** build sem avisos, CTest 100%, 35 pytest, FSD 0. **Publicada rev. 41** (`0.1.40-phase3-beta`, SHA `67bb06a6…967c2b`), assinatura/SHA pela URL pública e espelho ok. Commit e push no GitHub.
- **Não verificado no jogo:** se `SET_HELI_FORCE_ENGINE_ON` com réplica sem piloto ativo faz o helicóptero subir sozinho (o blend corrige pela velocidade, mas pode tremer); se o barco réplica fica estável com a correção horizontal; se `ANCHOR_BOAT` segura a réplica parada.

### Passo anterior — reconstrução + rev. 40 (Claude, 2026-12-20)
**2026-12-20 — Claude (Claude Code) — `rage_game_bridge.cpp` reescrito (incidente resolvido) + rev. 40: polícia em carros e efeito de tiro**
- **Pedido do usuário:** "Reescreva o arquivo" (depois do incidente abaixo), terminando a rev. 40 ("Polícia em carros e efeitos de tiro").
- **Incidente:** às 13:36 um script Python com `open(p,'w').write(open(p).read())` zerou `src/game/rage_game_bridge.cpp` (o `w` zera antes do `read`). Não havia cópia (repositório sem commits).
- **Reconstrução (2.393 linhas):** cada função foi recuperada do texto mais recente encontrado nos transcripts (`~/.claude/projects/...gtaiv-coop/*.jsonl` e `~/.codex/sessions/2026/12/19/*.jsonl`), com as edições posteriores reaplicadas por ordem de data. Ferramentas e trechos estão no scratchpad da sessão (temporário).
  - **Recuperadas verbatim** (texto completo nos registros): quase todo o arquivo: `Refresh`, `ReadLocalPlayerSnapshot`, ped remoto (spawn/update/drive-by/arma/identidade), dano, `CollectWorldEntities`, `ApplyWorldEntity`, missão, cutscene, polícia a pé, explosões, revive/respawn/reset, `BindWorldVehicle`, `SetPedVehicleSeat`, carroceria/faróis, ambiente, spawn/teleporte, estado do carro, procurado, cheats, `EnterNearestPartnerCarAsPassenger`, `BoardNearbyTaxi`, `TakeWorldDamageDealt`, `ApplyWorldDamage`.
  - **Reescritas por mim** (texto final perdido; refeitas pelo comportamento descrito e pelos chamadores): `LeaveLocalVehicleSeat`, final de `ReadLocalVehicle` (ordem das leituras), final de `ApplySeat` (decisão andar até a porta × warp), final de `ReleaseVehicle`, `ApplyRemoteVehicle`, `RemoveWorldEntity`, `SetWorldMirror` (densidades/polícia aleatória), `IsLocalVehicleJumpCinematic`, `SetSharedVehicleCinematic`, `IsLocalEnteringCar`, `CountMirroredEntities`, `ApplyWantedLevel` (pode ter perdido extras da versão de 15 linhas).
  - **Removido:** `SET_PLAYER_KEEPS_WEAPONS_WHEN_RESPAWNED` em `SetRespawnFallback` (a nativa já não estava no catálogo; as armas voltam pelo inventário de respawn).
  - **Conferência:** todas as 202 nativas do catálogo estão em uso no código (as 2 que sobraram, `IS_CAR_DEAD` e `PLAYER_HAS_CHAR`, não aparecem em nenhum registro de uso nem no binário da rev. 39). Os textos de log embutidos no binário batem com os da rev. 39, e as contagens de nativas no `.asi` só diferem em 4 (inlining e novas chamadas).
- **Rev. 40, polícia em carros** (`DirectPoliceAtPartners`, host): policial no carro com parceiro a ≤ 150 m: motorista persegue a réplica (`TASK_CAR_MISSION_PED_TARGET`, missão 4, 30 m/s, renovado a cada 4 s); passageiro a ≤ 40 m faz drive-by (`TASK_DRIVE_BY`, a cada 3 s); a ≤ 20 m com o carro devagar (< 3 m/s, `GET_CAR_SPEED`) desce (`TASK_LEAVE_CAR`) e passa a `TASK_COMBAT` a pé. Modo guardado em `PoliceTarget.mode`. No convidado, um policial passageiro espelhado que está atacando o jogador local faz `TASK_DRIVE_BY` real nele (renovado a cada 3 s; limpo ao parar).
- **Rev. 40, efeito de tiro:** o tiro do parceiro (a pé e no drive-by) mostra o traçante com `FIRE_SINGLE_BULLET` de dano 0 (o dano real continua vindo pelos eventos de dano).
- **Verificado:** build sem erros nem avisos, CTest 100%, 35 pytest, FSD 0. **Publicada rev. 40** (`0.1.39-phase3-beta`, SHA `07f34dd7…5cc8ae`): assinatura e SHA conferidos pela URL pública; espelho em `dist/proxmox/feed/`.
- **Não verificado:** nada testado no jogo. Como as funções reescritas podem diferir das originais, a rev. 40 precisa de um **teste geral** (ver "Testes pendentes"), não só dos itens novos.
- **Dados do ambiente retirados do git** a pedido do usuário: IPs (público, Proxmox, CT103, gateway, outra máquina), usuário `root`, caminho com o nome do usuário e modelo do roteador viraram marcadores em `HANDOFF.md` e `docs/RELAY.md`; os valores reais estão em `.cache/ivcoop-publisher/servers.local.md` (ignorado). O código já não tinha nada disso (o relay vem vazio e só é definido na build). O commit inicial foi refeito (`--amend`, nunca houve push), então o histórico não guarda os valores antigos.
- **Primeiro commit no git feito** a pedido do usuário (branch `main`, 124 arquivos; `build/`, `dist/`, `.cache/`, `*.pem` e binários ficam fora pelo `.gitignore`). Não houve push (não há remoto configurado).

### Passo anterior — rev. 39 (Claude, 2026-12-20)
**Fase 2, faróis e recarga (protocolo 5, compatível com a rev. 38)**
- **Pedido do usuário:** "Faróis e recarga".
- **Sem mudar o protocolo:** o byte `lights_on` do `VehicleSnapshot` virou `lights` (bits `VehicleLight::Headlights` e `TaxiLight`; valores acima de 3 são recusados). Um `true` da rev. 38 é lido como farol aceso. Nova flag `PlayerAnimFlag::Reloading` (1<<14), que a rev. 38 ignora.
- **Faróis:**
  - o GTA IV não tem nativa que leia se o farol está aceso. O motorista envia "farol aceso" pelo relógio dele (20h–6h, o farol automático da noite) e a luz de táxi livre de verdade (`ARE_TAXI_LIGHTS_ON`);
  - réplica: `FORCE_CAR_LIGHTS` 2 (aceso) ou 0 (volta à lógica do jogo) e `SET_TAXI_LIGHTS`, só quando mudam;
  - **limite:** ligar/desligar o farol na mão (tecla) **não** é sincronizado; exigiria ler o estado do farol na memória do veículo (engenharia reversa com o jogo rodando, assinatura em `src/game/signatures/`). Os valores 0/2 de `FORCE_CAR_LIGHTS` não estão confirmados no jogo.
- **Recarga:**
  - também não há nativa "está recarregando": a pé, pente vazio com munição sobrando (`GET_AMMO_IN_CLIP` + `GET_AMMO_IN_CHAR_WEAPON`) = recarga automática em andamento; pente que **cresceu** na mesma arma = recarga manual que acabou de terminar (enviada por 600 ms, chega atrasada);
  - réplica: na subida da flag, `SET_AMMO_IN_CLIP 0` na arma dela, para a IA recarregar (tem munição de reserva). Ignorado no carro e com a arma esvaziada pelo drive-by;
  - **não confirmado no jogo:** se a IA da réplica recarrega na hora com o pente vazio (talvez só quando for mirar).
- **199 nativas** (+ `ARE_TAXI_LIGHTS_ON`, `FORCE_CAR_LIGHTS`, `GET_AMMO_IN_CLIP`, `SET_AMMO_IN_CLIP`, `SET_TAXI_LIGHTS`, conferidas no catálogo SC-CL e na referência em `.cache/`).
- **Testes:** codec do byte de luzes (bit inválido recusado, os dois bits aceitos); farol e luz de táxi do carro do convidado chegam à réplica do host; flag de recarga chega à réplica.
- **Publicada rev. 39** (`0.1.38-phase3-beta`, SHA `56d43e67…8e120d`). Build sem avisos, CTest, 35 pytest, FSD, assinatura/SHA pela URL pública (bate com o build local) e espelho ok. **Não testado no jogo.**

### Passo anterior — rev. 38 (Claude, 2026-12-20)
**Fase 2: drive-by e portas/janelas do carro (protocolo 5)**
- **Pedido do usuário:** "Drive-by e portas do carro" (dos itens restantes da Fase 2).
- **Protocolo 5** (todos precisam da rev. 38): `VehicleSnapshot` ganha 3 bytes no fim: `doors_open`, `doors_damaged` (portas 0 diant. esq., 1 diant. dir., 2 tras. esq., 3 tras. dir., 4 capô, 5 porta-malas) e `windows_broken` (janelas 0–5). Bits acima de 6 são recusados. Nova flag `PlayerAnimFlag::DriveBy` (1<<13) no snapshot do jogador (sem mudar o formato dele).
- **Drive-by:**
  - quem atira: `IS_PED_DOING_DRIVEBY` no carro liga `DriveBy`, e a direção/inclinação vem da câmera (igual à mira a pé);
  - réplica sentada: `SET_CHAR_WILL_DO_DRIVEBYS` + `TASK_DRIVE_BY` na coordenada mirada (25 m), renovado quando a mira muda (≥ 250 ms) ou a cada 1,5 s; ao parar, `CLEAR_CHAR_TASKS`;
  - **só visual:** a arma da réplica fica **sem munição** (`SET_CHAR_AMMO 0`), para nunca disparar balas de verdade no outro PC (o dano do atirador já chega pelos eventos de dano de jogador/mundo). Ao descer do carro, a munição da arma volta a 9999 para a mira a pé;
  - **não confirmado no jogo:** os parâmetros de `TASK_DRIVE_BY` (ângulo 360, 0, false, 100) vêm do catálogo sem nomes; e a réplica pode recusar o drive-by sem munição. Se não aparecer nada, testar com munição e outra solução para as balas.
- **Portas e janelas:**
  - o motorista lê 4×/s (cache, 18 nativas por leitura): `GET_DOOR_ANGLE_RATIO > 0,3` = aberta, `IS_CAR_DOOR_DAMAGED`, `IS_VEH_WINDOW_INTACT`;
  - réplica: `OPEN_CAR_DOOR`/`SHUT_CAR_DOOR` na mudança e a cada 0,5 s; dano só acumula (`BREAK_CAR_DOOR`, `SMASH_CAR_WINDOW`);
  - **não confirmado no jogo:** se `IS_CAR_DOOR_DAMAGED` significa porta arrancada ou só amassada (se for amassada, a réplica arrancaria a porta à toa), e quais índices de janela são o para-brisa.
  - só carros dirigidos por parceiros (não o tráfego espelhado nem carros parados).
- **194 nativas** (+ `BREAK_CAR_DOOR`, `GET_DOOR_ANGLE_RATIO`, `IS_CAR_DOOR_DAMAGED`, `IS_PED_DOING_DRIVEBY`, `IS_VEH_WINDOW_INTACT`, `OPEN_CAR_DOOR`, `SET_CHAR_WILL_DO_DRIVEBYS`, `SHUT_CAR_DOOR`, `SMASH_CAR_WINDOW`, `TASK_DRIVE_BY`, conferidas no catálogo SC-CL e na referência em `.cache/`).
- **Testes:** codec das máscaras (ida e volta, bits inválidos e snapshot do protocolo 4 recusados); portas/janelas do carro do convidado chegam à réplica do host e fechar a porta propaga; flag `DriveBy` e inclinação chegam à réplica.
- **Publicada rev. 38** (`0.1.37-phase3-beta`, SHA `678a1c26…9cc50`). Build sem avisos, CTest, 35 pytest, FSD, assinatura/SHA pela URL pública (bate com o build local) e espelho ok. **Não testado no jogo.**

### Passo anterior — rev. 37 (Claude, 2026-12-20)
**Fase 2: polícia do host contra o convidado e explosões sincronizadas (protocolo 4)**
- **Pedido do usuário:** "Polícia e explosivos" (dos itens restantes da Fase 2).
- **Protocolo 4** (todos precisam da rev. 37): pedestres do espelho ganham `weapon` (arma na mão) e `target_player`, com a flag `Attacking`; novo pacote `WorldExplosion` (54, também em `data/protocol/packets.json`).
- **Polícia contra o convidado:**
  - host, 1×/s com estrelas (`DirectPoliceAtPartners`): policial **a pé** (tipo de ped 6 ou modelo de policial) mais perto de um parceiro do que do host, a até 60 m, recebe `TASK_COMBAT` contra a réplica do parceiro (renovado a cada 4 s); sem estrelas ou fora do alcance, `CLEAR_CHAR_TASKS` devolve o policial à IA dele;
  - o alvo vai no espelho do mundo; o runtime do convidado só mantém `Attacking` quando o alvo é ele;
  - convidado: o policial espelhado recebe a arma do host (pistola se nenhuma) e faz `TASK_COMBAT` contra o jogador local, com a IA do próprio jogo; tiros, mira e dano são locais e reais. A posição só é corrigida acima de 12 m (os dois lados perseguem o mesmo jogador);
  - **limite:** policiais em carros continuam com a IA do host (perseguem só o host).
- **Explosões:**
  - detecção a cada tick (`DetectExplosion`): `IS_EXPLOSION_IN_SPHERE` (raio de 120 m) nos tipos sincronizados 0–7 e 12–14 (granada, molotov, foguete, combustível, carro, avião, bomba de gasolina, moto, barco, navio, caminhão), depois busca binária com `IS_EXPLOSION_IN_AREA` até uma caixa de ~2 m. A metade testada primeiro alterna, para achar várias explosões ao mesmo tempo. Repetições a até 6 m em 3 s são ignoradas;
  - "causada por mim" = a munição de alguma arma explosiva caiu nos últimos 10 s (granada, molotov, RPG, lança-granadas, pipe bomb, AA12 explosiva, sniper explosiva, sticky bomb);
  - convidado só envia o que causou; o host envia toda explosão perto dele ou dos parceiros (um foco por tick) e repassa as dos convidados aos outros;
  - reprodução com `ADD_EXPLOSION`; a explosão reproduzida entra na lista de recentes, então nunca é detectada e reenviada (regra 7). Limite de 10 por segundo;
  - Fogo Amigo desligado: explosão de **outro jogador** a até 20 m deixa o jogador local invencível por 1,5 s. Explosões do mundo (carro do host) machucam normalmente;
  - a invencibilidade do jogador agora tem um só ponto de aplicação (`RefreshInvincibility`: revive, cutscene e escudo de explosão). De quebra, a falha de revive agora também desfaz a invencibilidade.
  - **limite:** só a explosão é sincronizada, não o voo da granada/foguete nem a animação de arremesso.
- **184 nativas** (+ `ADD_EXPLOSION`, `IS_EXPLOSION_IN_AREA`, `IS_EXPLOSION_IN_SPHERE`, `TASK_COMBAT`, conferidas no catálogo SC-CL e na referência em `.cache/`). Os números dos tipos de explosão 3–14 vêm do enum do GTA IV, não do catálogo (que só lista 0–2): **confirmar no jogo**.
- **Testes:** novo `TestPoliceAndExplosions` (codec de alvo/arma e de explosão; host chama a polícia com e sem estrelas; convidado só ataca com o próprio alvo; granada do convidado reproduzida no host com escudo e sem eco; explosão do mundo sem escudo; foguete do host com escudo; explosão não causada pelo convidado não é enviada).
- **Publicada rev. 37** (`0.1.36-phase3-beta`, SHA `a8f1c535…49440`). Build sem avisos, CTest, 35 pytest, FSD, assinatura/SHA pela URL pública (bate com o build local) e espelho ok. **Não testado no jogo.**

### Passo anterior — rev. 36 (Claude, 2026-12-20)
**Fase 3: recompensa da missão, chamada automática e cutscene sem parceiros**
- **Pedido do usuário:** "Seguir com a Fase 3" (sem testar no jogo antes).
- **Recompensa da missão** (`MissionRewardSync`, tipo 68):
  - o host guarda o dinheiro (`STORE_SCORE`, `0x1E203014`) quando sai do free roam e compara ao voltar;
  - se ganhou, envia o valor aos convidados (limite de $1.000.000), e cada um soma ao próprio dinheiro com `ADD_SCORE` (`0x537379A8`). O convidado nunca reenvia;
  - heurística: missão falhada não paga (não há ganho), mas o que o host gastar durante a missão reduz o valor;
  - HUD por 6 s: `status.mission_reward` (convidado) e `status.mission_reward_shared` (host).
- **Chamada automática:** 1,5 s depois de a missão ficar jogável (fim da cutscene de abertura, se houver), o host envia o mesmo "venham até mim" da tecla Y, uma vez por missão. Quem está a até 25 m ignora. O Y manual continua igual.
- **Cutscene do host:**
  - o host esconde as réplicas dos parceiros (sem desenho nem colisão; reaplicado a cada tick, cobre quem entra no meio e réplicas recriadas);
  - o convidado esconde o boneco do host e fica invencível (`SET_PLAYER_INVINCIBLE`) até a cutscene acabar. Um revive em andamento devolve esse estado ao terminar, e o fim da sessão limpa tudo.
- **180 nativas** (+ `ADD_SCORE` e `STORE_SCORE`, conferidas no catálogo SC-CL e na referência em `.cache/`).
- **Testes:** `TestMissionSync` ampliado (codificação da recompensa e limite, chamada automática, parceiros escondidos e proteção na cutscene, recompensa de $2500 paga uma vez, missão sem ganho não paga).
- **Publicada rev. 36** (`0.1.35-phase3-beta`, SHA `600b528c…dcfb6`), protocolo 3. Build sem avisos, CTest, 35 pytest, FSD, assinatura/SHA pela URL pública (bate com o build local) e espelho `dist/proxmox/feed/` ok. **Não testado no jogo.**
- **Itens da Fase 3 não feitos e por quê:** objetivos/legendas do host exigem interceptar o texto da tela (engenharia reversa com o jogo rodando); inimigos da missão no espelho exigem decidir como espelhar entidades de script; esperar no marcador exige detectar o marcador.

### Passo anterior — rev. 35 (Claude, 2026-12-20)
**início da Fase 3 (missões e cutscenes v1, backup de saves por sessão)**
- **Pedido do usuário:** "Iniciar Fase 3". Sem teste no jogo (os testes entram na lista em aberto).
- **Modelo:** a história do **host** conduz a sessão (autoridade do host, como na Fase 2). O convidado não roda a missão; ele acompanha o host e vê o estado na tela.
- **Detecção no host** (`RageGameBridge::ReadMissionStatus`, a cada 250 ms):
  - em missão: `GET_MISSION_FLAG` (`0x2BC64736`);
  - em cutscene: `GET_CUTSCENE_TIME > 0` e `!HAS_CUTSCENE_FINISHED`;
  - nome da missão: o script thread **mais novo** vivo quando a flag sobe (`signatures::NewestScriptThreadName`, lido da `ScriptThreadArray`). É uma heurística: pode pegar outro script iniciado junto.
- **Protocolo** (tipos já reservados; **sem mudar o protocolo 3**, pacotes desconhecidos são ignorados):
  - `MissionStateSync` (64): estado, nome, votos, jogadores; enviado na mudança e a cada 2 s;
  - `CutsceneSkipVote` (81): convidado → host, só o próprio `player_id`;
  - `MissionForceStart` (66): "venham até mim" com um ponto de spawn ao lado do host (reusa o teleporte seguro da entrada).
- **Tecla Y** (só com o jogo em foco):
  - na cutscene do host: vota para pular, um voto por cutscene. Com todos votando, o host chama `STOP_CUTSCENE` (`0x50FF1428`); o script da missão segue ao ver `HAS_CUTSCENE_FINISHED`. **Não confirmado no jogo**;
  - host em missão sem cutscene: traz os parceiros até ele (limite de 1 a cada 5 s).
- **HUD:** linha azul com o estado (`status.mission_cutscene_vote`, `status.mission_host_running`, `status.mission_host_pull`, em pt-BR/en-US).
- **Backup de saves por sessão (regra 6 do AGENTS):**
  - antes de abrir o jogo, o launcher copia as pastas de `save_paths` do manifesto para `%LOCALAPPDATA%\IV-COOP\save_backups\<data-hora>\`, mantendo as 5 mais novas (`snapshot_saves` em `src/installer/ivcoop_installer.py`);
  - se o backup falhar, **o jogo não abre** (`launcher.error.save_backup`);
  - o launcher **não** se atualiza pelo feed. O pacote novo em `dist/proxmox/ivcoop-launcher.zip` precisa ser entregue aos jogadores à mão; o zip anterior ficou no scratchpad da sessão.
- **178 nativas** (+ `GET_MISSION_FLAG`, `GET_CUTSCENE_TIME`, `HAS_CUTSCENE_FINISHED`, `STOP_CUTSCENE`, conferidas no catálogo).
- **Testes:** novo `TestMissionSync` (ENet loopback: estado chega ao convidado, puxar, votos 1/2 → 2/2 → pula uma vez, volta ao free roam) e 2 pytest (snapshot e bloqueio do launcher).
- **Publicada rev. 35** (`0.1.34-phase3-beta`, SHA `95f8d2c2…76745`). Build, CTest, 35 pytest, FSD, assinatura/SHA pela URL pública e espelho ok. **Não testado no jogo.**

### Passo anterior — rev. 34 (Claude, 2026-12-20)
**cheats desfeitos por completo, cover do parceiro, testes pendentes consolidados**
- **Decisão do usuário:** seguir sem testar no jogo; os testes ficam em aberto na seção "Testes pendentes no jogo", consolidada nesta sessão (revs. 15–34).
- **Política de cheats completa:**
  - `RecordCheatFreeState` (a cada 0,5 s sem cheat) grava vida, procurado, armas por slot (1–11) + munição + arma na mão, clima e o carro mais próximo (8 m);
  - `UndoCheat` restaura tudo:
    - armas: `REMOVE_ALL_CHAR_WEAPONS` e devolve as anteriores com munição e a arma na mão;
    - clima: só no host (no convidado, a sincronização do host já corrige);
    - carro gerado: apaga o carro **parado, vazio**, a até 8 m, que não era o mais próximo antes e não é de jogador, réplica ou espelho;
  - só age depois do primeiro registro (`safe_state_recorded_`);
  - **o colete não é desfeito**: nenhuma nativa reduz colete.
- **Cover do parceiro:**
  - flag `InCover` vem de `IS_PED_IN_COVER`;
  - a réplica faz `TASK_PUT_CHAR_DIRECTLY_INTO_COVER(int ped, float x, float y, float z, int time)`. Assinatura do HappinessMP **confirmada no handler do exe** (`0xBBA480`: `args[1..3]` via `movss`, `args[0]`/`args[4]` inteiros);
  - no cover, as tarefas de andar/mirar ficam suspensas; ao sair, `CLEAR_CHAR_TASKS`.
- **Relay P2P (hole punching) analisado e despriorizado:**
  - o relay roda na LAN do host (vê o host como `<GATEWAY_LAN>`), então uma tentativa direta a partir da internet falharia sempre e só somaria ~2 s a cada entrada; com CGNAT também não funcionaria;
  - a autenticação de registro exigiria uma chave embutida no `.asi` (extraível), sem segurança real.
- **174 nativas**, todas conferidas com o catálogo.
- **Publicada rev. 34** (`0.1.33-phase2-beta`, SHA `70dcf14f…92cc7`), protocolo 3. Build sem avisos, CTest, 33 pytest, FSD, assinatura/SHA e espelho ok. **Não testado no jogo.**

### Passo anterior — rev. 33 (Claude, 2026-12-20)
** experimento 3a, parceiros como player peds (`CREATE_PLAYER`)**
- **Opção local e experimental**, padrão **desligado**: tecla **=** no F9, dentro de uma sessão (`ToggleExperimentalPlayerPeds`); linha `menu.player_peds` no menu; desligada ao encerrar a sessão.
- **Ligada** (`RageGameBridge::SpawnPartnerAsPlayer`):
  1. cada parceiro vira um jogador do jogo via `CREATE_PLAYER(slot, x, y, z, &player)`, com slot 1–3 (`id < local_id ? id + 1 : id`; o slot 0, local, nunca é usado);
  2. `CHANGE_PLAYER_MODEL` → `GET_PLAYER_CHAR` (o modelo recria o ped);
  3. `SET_PLAYER_CONTROL(player, false)`, para as tarefas de movimento atuais conduzirem o ped; o resto do setup é o mesmo do ped NPC.
- **Não há como apagar um player:** `DELETE_PLAYER()` não recebe parâmetro e remove o **jogador local**, **nunca usar**. Ao sair, o ped é escondido (`SET_CHAR_VISIBLE` / `SET_CHAR_COLLISION` false, `FREEZE_CHAR_POSITION`) e reaproveitado para o mesmo id (`created_players_`). Peds escondidos são excluídos da varredura do mundo (`IsPlayerPed`).
- **Falha** (player ≤ 0, igual ao local ou sem ped): volta sozinho a peds NPC e desliga o experimento.
- **Cada passo vai para o `ivcoop.log`:** `Experimental player ped: CREATE_PLAYER(slot N) -> player M`, `partner X is game player M` ou a falha.
- **Objetivo do teste no jogo:** descobrir se o `CREATE_PLAYER` funciona fora do modo online, se o ped tem as animações de jogador e se aparece algum efeito colateral (HUD, câmera, missões). Só depois disso vem o 3b (repassar os controles do parceiro), que exige depuração com o jogo rodando.
- **Publicada rev. 33** (`0.1.32-phase2-beta`, SHA `76e43e42…05a8`), protocolo 3. Build sem avisos, CTest (alternância local, exige sessão, passa o ID local, desliga ao desconectar), 33 pytest, FSD, assinatura/SHA e espelho ok. **Não testado no jogo.**

### Passo anterior — rev. 32 (Claude, 2026-12-20)
** rotação dos carros pela física (`CPhysical::SetTurnSpeed`)**
- **Engenharia reversa (exe CE 1.2.0.59 deste PC):**
  - só existem **duas** funções com a estrutura do setter de velocidade: `0xB25F10` (chama o `phInst` vtable `+0xA8`) e `0xB26060` (vtable `+0xB0`);
  - a `0xB26060` é chamada pela nativa `SET_OBJECT_INITIAL_ROTATION_VELOCITY` (impl `0xA06A30`): é o **`CPhysical::SetTurnSpeed`**. Os chamadores de `0xB25F10` (`SET_OBJECT_INITIAL_VELOCITY`, `SET_CHAR_VELOCITY`, `SET_CAR_FORWARD_SPEED`) reconfirmam o `SetMoveSpeed`.
- **Implementado:**
  - `ResolvePhysicsAddresses` também deriva o `set_turn_speed` em tempo de execução: handler → impl → chamada cujo alvo casa com o padrão "gêmeo" e tem `FF 92 B0 00 00 00` em `+0x89`. Ele é opcional. O `SetMoveSpeed` agora também exige `FF 92 A8 00 00 00` em `+0x89`. Replay offline contra o exe: ok.
  - `rage::SetVehicleTurnSpeed` (rad/s, eixos do mundo).
  - `BlendVehicleRotation` (`replica_motion.hpp`, testado):
    - no chão, só guinada = taxa de giro do alvo (estimada entre alvos consecutivos, até ±3 rad/s) + erro ÷ 0,2 s (máximo 4 rad/s); pitch e roll ficam com a suspensão;
    - no ar, o erro completo (eixo-ângulo de `alvo·conj(atual)`);
    - acima de 25°, `SET_VEHICLE_QUATERNION` direto.
  - `BlendReplicaCar` usa o `SetTurnSpeed` quando disponível (sem teleportes de orientação); senão, o caminho da rev. 31.
- **Avaliado e não feito:** corrigir peds por `SetPedMoveSpeed`. O deslocamento a pé no GTA IV vem da animação e reescreve a velocidade a cada frame (o ped "patinaria"); a solução real é o item de controles abaixo.
- **Pesquisa do item "animações como no online":**
  - existe a nativa `CREATE_PLAYER(uint playerId, x, y, z, Player*)` (`0x335E3951`), usada pelos scripts do modo online: pode criar o parceiro como player ped real;
  - reproduzir os **controles** do parceiro nele (como o IV-Network, `CPad`/`IPadData`, troca de pad durante o processamento do player remoto) exige localizar e interceptar o processamento de entrada **com o jogo rodando** (depurador); não dá para validar só estaticamente.
- **Publicada rev. 32** (`0.1.31-phase2-beta`, SHA `f26c21c3…bf66c`), protocolo 3. Build sem avisos, CTest (testes de rotação em `TestVehicleBlend`), 33 pytest, FSD, assinatura/SHA pela URL pública e espelho ok. **Não testado no jogo.** O log deve mostrar `Engine physics ready (CPhysical::SetMoveSpeed + SetTurnSpeed)`.

### Passo anterior — rev. 31 (Claude, 2026-12-20)
** veículos movidos pela física do motor, como no online do GTA IV**
- **Relato do usuário (rev. 30 no jogo):** sincronização ruim, NPCs não sincronizam, **veículos sempre "rebaixados"**, animações ruins entre jogadores. Pedido: trazer como o GTA IV online funciona.
- **Diagnóstico:**
  - As réplicas de carro eram movidas por nativas de script de teleporte/empurrão (`SET_CAR_COORDINATES_NO_OFFSET`, `SET_VEHICLE_QUATERNION`, `SET_CAR_FORWARD_SPEED`) várias vezes por segundo. Teleportes reiniciam a suspensão, e o carro senta no chassi (causa provável do "rebaixado").
  - O online do GTA IV (e o IV-Network, `GTA-Network/IV-Network`, `CVehicleEntity::Interpolate` / `CPlayerEntity::Deserialize`) aplica **velocidade linear/angular direto na física** (`CPhysical::SetMoveSpeed/SetTurnSpeed`), compensa o erro de posição em ~100–400 ms e só teleporta acima de ~20 m.
  - Para o jogador a pé, eles reproduzem o **estado dos controles** num player ped (`SetControlState`), e a animação nativa roda.
- **Engenharia reversa no `GTAIV.exe` CE 1.2.0.59 deste PC** (estática, com `pefile`):
  - registro das nativas: `push <handler>; push <hash>; call <register>`;
  - `SET_CHAR_VELOCITY` (handler `0xBA1B70`) → impl `0xBAC700`: `mov ecx,[0x18B6F1C]` (pool de peds), `call 0x499D20` (`CPool::GetAt(handle)`), `call 0xB25F10` (**`CPhysical::SetMoveSpeed(const CVector*)`**, thiscall, `ret 4`, repassa ao `phInst` via vtable+0xA8);
  - `GET_CAR_SPEED_VECTOR` (handler `0xBC5C60`) → impl `0xBCAA10`: `mov ecx,[0x12E22A4]` (pool de veículos), mesmo `GetAt`;
  - a região de `0x499D20` está cifrada em disco (só decodifica em execução): **não presuma bytes dela**.
- **Implementado:**
  - `signatures::ResolvePhysicsAddresses` **deriva tudo em tempo de execução** a partir dos handlers, sem endereço fixo. Valida os padrões das duas impls, o `GetAt` comum, o prólogo do `SetMoveSpeed` (`56 8B F1 8B 46 38 85 C0`) e os slots de pool dentro da imagem. O replay offline em Python bate com o exe real.
  - `rage::HasEnginePhysics` / `SetPedMoveSpeed` / `SetVehicleMoveSpeed`: resolvem preguiçosamente na thread de script, com chamada protegida por SEH (thiscall via `__fastcall`). Em qualquer falha caem para as nativas antigas e logam.
  - `BlendVehicleMotion` (`replica_motion.hpp`, puro/testado):
    - velocidade = velocidade do motorista + erro/0,3 s (máximo 10 m/s);
    - no chão, a altura e a velocidade vertical ficam com a física;
    - teleporte só acima de 15 m (`SET_CAR_COORDINATES` com apoio no chão);
    - rotação corrigida acima de 4°, no máximo 4×/s (imediato acima de 25°).
  - `DriveReplicaCar` usa isso primeiro.
  - **Diagnóstico de NPCs** a cada 10 s no `ivcoop.log`:
    - host: `World mirror (host): tracking P peds and C vehicles…` / `sending N entities to player X`;
    - convidado: `host sent … ; in game now …` (`CountMirroredEntities`).
  - Bug achado na revisão: a janela de 48 bytes não alcançava a chamada no handler (+0x2C); corrigido para 64.
- **Publicada rev. 31** (`0.1.30-phase2-beta`, SHA `4f1e49d5…bebaa`), protocolo 3 (compatível com a rev. 30). Build sem avisos, CTest (com `TestVehicleBlend`), 33 pytest e FSD ok; assinatura/SHA pela URL pública ok; espelho `dist/proxmox/feed/` atualizado. **Não testado no jogo.** No log deve aparecer `Engine physics ready (CPhysical::SetMoveSpeed)…`.

### Passo anterior (Claude, 2026-12-20 — validação do HANDOFF)
- Validado o HANDOFF contra o feed, os artefatos, o cache do CMake, o plugin instalado, os serviços do CT103 e os logs do jogo.
- O build reproduzia o SHA da rev. 30.
- A sessão da rev. 30 caiu às 01:03 (`Lost connection to host`), e o log do host não estava disponível.

## Estado atual (resumo)
- **Repositório git:** branch `main`, público em **https://github.com/diegoredi/iv-coop** (licença MIT, `CONTRIBUTING.md`) desde 2026-12-20. Autor dos commits: e-mail noreply do GitHub (configurado no `.git/config` local); não use e-mail pessoal. Antes de cada push, confira que nada de `.cache/`, chaves, senhas ou IPs reais entrou (ver `.cache/ivcoop-publisher/servers.local.md`). Faça commit a cada tarefa concluída. As builds chegam aos jogadores pelo feed do launcher, não pelo git.
- **Build:** `cmake --preset win32-release` + `cmake --build --preset win32-release` gera `build/win32-release/Release/ivcoop.asi` (Win32/x86). Testes: `ctest --preset win32-release`, `python tools/fsd_check.py`, `python -m pytest tests`. Tudo passava em 2026-12-20 (validado: o código atual reproduz o SHA da rev. 30).
- **Endereços reais (IP público, Proxmox, CT103, roteador):** só no arquivo local `.cache/ivcoop-publisher/servers.local.md` (fora do git). Os documentos usam os marcadores `<IP_PUBLICO>`, `<IP_PROXMOX>`, `<IP_CT103>` e `<GATEWAY_LAN>`.
- **Launcher 2.0 / GitHub Releases (desde a rev. 42):** canal principal no GitHub, espelho em `beta/v2/`, canal antigo em `beta/` para o launcher 1.x. Ver `docs/AUTOUPDATE.md`.
- **Feed de atualização (launcher):** container **CT103 `ivcoop-updates`** no Proxmox `<IP_PROXMOX>` (SSH com chave), arquivos em `/srv/ivcoop-updates/beta/`. URL pública: `https://<IP_PUBLICO>:18443/ivcoop/beta/latest.json` (CA interna do Caddy). Chave de assinatura: `.cache/ivcoop-publisher/signing/release-private.pem`. Revisões assinadas ficam em `dist/proxmox/beta-revision-N/`. Passo a passo em `docs/AUTOUPDATE.md` e na seção "Publicar uma revisão" abaixo.
- **Revisão publicada e verificada atualmente:** **64** (`0.1.63-phase3-beta`), **protocolo 5**, launcher **2.1 (revisão 3)**: GitHub `v0.1.63-rev64` (asi `71e1a23e…`, sem relay) + espelho `beta/v2/`, e canal antigo `beta/` (asi `59d04ceb…`, com relay), todos verificados.
- **`src/game/rage_game_bridge.cpp` foi reconstruído na rev. 40** depois de ser zerado (ver "Último passo"): parte das funções foi reescrita e precisa de teste geral no jogo.
- **Mudanças da rev. 34:** desfazer completo de cheats (armas, carro gerado, clima); cover do parceiro.
- **Mudanças da rev. 33:** experimento local (tecla = no F9) com parceiros como player peds via `CREATE_PLAYER` (**removido em 2026-12-22**; a tecla `=` agora cria o jogador de teste do protótipo etapa A).
- **Mudanças da rev. 32:** rotação dos carros réplica por `CPhysical::SetTurnSpeed` (derivado em tempo de execução).
- **Mudanças da rev. 31:** carros réplica movidos por `CPhysical::SetMoveSpeed` (resolvido em tempo de execução) no estilo do netcode do GTA IV; diagnóstico periódico do espelho de NPCs.
- **Mudanças da rev. 27:** a captura em memória e a reposição de armas substituem a nativa `0x6C321179`, que falhou no log da rev. 26. O espelho ativa após receber NPCs do host e usa lotes de até 20 entidades. As réplicas de veículos corrigem posição e rotação progressivamente, com reposicionamento direto para grandes desvios.
- **Mudanças da rev. 28:** inclui protocolo 2, identidade compartilhada do carro de tráfego, os ajustes de corrida e condução e espelhamento de NPCs e veículos com base nos dados disponíveis por área. Todos os participantes precisam atualizar para a rev. 28 antes de testar.
- **Mudanças da rev. 29:** mantém o protocolo 2. A câmera de salto alcança passageiros do mesmo carro, a entrada em veículos tem reserva local, a mira livre funciona pelo estado de câmera e o espelho conserva NPCs e tráfego durante a pausa. A descoberta foi ampliada para até 40 pedestres e 24 carros por amostragem, enviados em lotes de até 20 entidades.
- **Mudanças da rev. 30:** protocolo 3, lista confiável de entidades do host, remoção da população local independente durante o espelho, velocidade em coordenadas do mundo e física de solo separada do estado no ar.
- **Rede:** snapshots a ~30 Hz, carimbados com o relógio do remetente (`net::RemoteClock`), interpolação com 100 ms de atraso.
- **Relay UDP:** `ivcoop-relay.service` no CT103 (`<IP_CT103>`), **só UDP 7788** (redirecionada no roteador). Detalhes em `docs/RELAY.md`.
- **Implementado (Fase 1 completa em código; Fase 0 com o crash logger ligado):**
  - Sessão ENet host/join, código de convite, descoberta LAN, handshake (protocolo/episódio/versão), reconexão, menu de sessão.
  - Sync de jogador (ped remoto: andar/correr/sprint, agachar, pular, nadar) e de veículos de qualquer modelo (motorista/passageiro com entrada/saída animadas, correção suave, pose estacionada, táxi co-op).
  - Crash logger: `ivcoop_crash.log`.
  - `EpisodeGuard` + manifests em `data/episodes/`, hook de tick RAGE via MinHook + pattern scanning (CE 1.2.0.59).
  - Instalador GUI/CLI, launcher com auto-update assinado (Ed25519), verificação de dependências.
  - Log de diagnóstico `ivcoop.log`.
  - Relay UDP de porta única (ninguém abre portas), com peers virtuais no ENet do host e fallback para o IP direto. **Validado no jogo.**
  - Fase 2 (parcial): blips dos parceiros, hora/clima do host e arma na mão do parceiro (rev. 15), entrada ao lado do host (rev. 16), vida/colete e Fogo Amigo (rev. 19), rede a 30 Hz (rev. 20), revive e respawn ao lado do parceiro (rev. 21), extras do carro, procurado compartilhado e mira (rev. 22), espelho do tráfego/pedestres/polícia (rev. 23). O log da rev. 26 registra a execução parcial desses fluxos. A validação de comportamento dos dois lados continua pendente.
- **Fase 3 v1 (rev. 35):** estado de missão/cutscene do host, voto para pular (Y) e "venham até mim" (Y), backup de saves por sessão no launcher.
- **Fase 2 (rev. 37):** policiais a pé do host atacam o parceiro mais próximo; explosões sincronizadas (detectadas, enviadas e reproduzidas).
- **Fase 2 (rev. 38):** drive-by visual na réplica (sem balas reais); portas abertas, portas danificadas e janelas quebradas do carro do parceiro.
- **Fase 2 (rev. 39):** faróis noturnos e luz de táxi no carro do parceiro; animação de recarga na réplica.
- **Fase 2 (rev. 41):** barcos (flutuam pela água, âncora parados) e helicópteros (seguem o piloto no ar, hélice girando) com física própria nas réplicas.
- **Fase 2 (rev. 40):** policiais em carros perseguem, fazem drive-by e descem para atacar o parceiro; traçante visual do tiro do parceiro.
- **Fase 3 (rev. 36):** recompensa da missão do host repassada aos convidados, chamada automática no início da missão, parceiros escondidos e convidado protegido durante a cutscene do host.
- **Só esqueleto (quase sem código):** `activities`, `skins`, `animations`, `comms`, `overlay_manager`.
- **Nativas:** IDs em `src/game/signatures/native_ids.hpp`. Sempre tire os IDs do catálogo `NativeFunction/SC-CL` `bin/include/GTAIV/natives32.h` (assinaturas) / `consts32.h` (enums); eles **não** são hashes do nome.

## Testes pendentes no jogo (em aberto)
**Protótipo etapa A + linha do tempo (repetir na rev. 58)** (sozinho, sem sessão; guardar `ivcoop.log` e `ivcoop-timeline.log`)
- [x] (rev. 54, pelo log) F9 → `=`: aparece um segundo Niko 2 m à direita; log `Player peds ready`, `Player peds: game player 1 created`, `CPlayerPed::ProcessInput hooked`.
- [ ] **FALHOU na rev. 54 (fica parado; ver "Último passo").** Ele repete andar, correr, pular, escalar, socar/chutar, agachar, cobertura 1 s depois (log `Test player: N input frames played` subindo). Anotar o que ele **não** repete.
- [ ] Nada quebra no jogador local (câmera, HUD, controles) enquanto ele existe; some depois de 2 min ou com `=` de novo, sem travar.
- [ ] `ivcoop-timeline.log` tem um bloco por segundo com o que foi feito; a IA reconstrói e pergunta ao usuário se foi exatamente isso.

> Decisão do usuário (2026-12-20): seguir o desenvolvimento e deixar estes testes para depois. Ao testar, marque `[x]`, anote o resultado e guarde o `ivcoop.log` **dos dois PCs** (host e convidado). Todos usam a revisão publicada mais recente (protocolo 5 desde a rev. 38: todos na mesma revisão).

**Revs. 43–44: correções de 2026-12-21** (launcher 2.1 na rev. 44: conferir que o 2.0 se atualiza sozinho e que o antivírus não acusa) (prioridade; guardar o `ivcoop.log` dos dois PCs)
- [ ] Log do host: `Engine pool listing ready` (e não `Engine pool listing disabled`); `tracking N peds and M vehicles` com N/M variando, não preso no teto.
- [ ] Convidado entra como motorista num carro do tráfego (andando e parado): log `Claiming traffic car` no convidado e `Traffic vehicle handed to player 2` no host; ele dirige e o host vê o carro andando. Se recusar, anotar a linha `Hand-over of traffic car … refused: <motivo>`.
- [ ] Carro do parceiro e tráfego espelhado sem chiado de roda travada nem fumaça; sem tremer nas curvas.
- [ ] Mira no carro (motorista e passageiro): a réplica se inclina e mira; **nenhuma bala sai da réplica** (ninguém toma dano em dobro).
- [ ] Mesmos NPCs, carros e policiais nos mesmos lugares perto do convidado; viaturas e policiais perseguindo aparecem para os dois.

**Rev. 40: teste geral depois da reconstrução do `rage_game_bridge.cpp`** (prioridade)
- [ ] Sessão normal: entrar, andar, mirar, atirar, entrar/sair de carro como motorista e passageiro, táxi, tráfego espelhado, morte/revive, teleporte "venham até mim", missão do host. Comparar com a rev. 39 e anotar qualquer diferença.
- [ ] Carro de tráfego tomado pelo convidado: entregue pelo host sem duplicar; ao sair, volta ao espelho e some depois.
- [ ] Assento recusado pelo host: o convidado sai/cancela a entrada (`LeaveLocalVehicleSeat`, reescrita).
- [ ] Polícia em carros: com procurado, viatura persegue o parceiro, passageiro atira de dentro (nos dois PCs), e os policiais descem quando o carro do parceiro para perto.
- [ ] Traçante do tiro do parceiro aparece sem causar dano extra.

**Rev. 42: launcher 2.0**
- [ ] Launcher 1.x: baixa a rev. 42 do Proxmox e o jogo mostra o aviso "Launcher do IV-COOP desatualizado"; relay continua funcionando.
- [ ] Launcher 2.0 (zip privado): atualiza pelo GitHub, grava `plugins/ivcoop-launcher.txt` e o log mostra `Relay: ... (from the launcher)`.
- [ ] Auto-atualização: publicar um launcher de revisão 3 e conferir que o 2.0 se substitui e reabre sozinho, mantendo `update.local.json`.

**Rev. 41: barcos e helicópteros**
- [ ] Helicóptero do parceiro: decola, paira, inclina e pousa igual nas duas telas, com a hélice girando; o passageiro voa junto sem tremer.
- [ ] Barco do parceiro: flutua na altura da água, segue o rumo e não afunda nem pula; parado sem motorista, fica no lugar (âncora).
- [ ] Helicóptero da polícia e barcos do tráfego do host aparecem certos no convidado.

**Conexão e base**
- [ ] Queda da sessão da rev. 30 (01:03): repetir uma sessão longa (> 10 min) e, se cair, pegar o log do host.
- [ ] Versão no F9 e faixa ao carregar mostram a revisão atual nos dois PCs.

**Física dos carros (revs. 31–32)**
- [ ] Log: `Engine physics ready (CPhysical::SetMoveSpeed + SetTurnSpeed)`; nenhum `Engine physics faulted` / `Native … faulted`.
- [ ] Carro do parceiro e do tráfego espelhado **sem ficar rebaixado**; altura e suspensão normais.
- [ ] Reta, curva, rampa, ré, salto: movimento suave, sem tremer nem teleportar; rodas girando.
- [ ] Trocar o motorista; entrar como passageiro com F (porta mais próxima, sem roubar o motorista).

**Mundo / NPCs (revs. 23–31)**
- [ ] Linhas `World mirror (host): tracking …` e `World mirror (client): host sent … in game now …` a cada 10 s: os números do convidado acompanham os do host?
- [ ] Mesmos NPCs, tráfego e polícia no mesmo cruzamento; depois de o host pausar.
- [ ] Tiro/atropelamento do convidado em NPC espelhado afeta o host (o NPC morre para os dois).

**Experimento 3a (rev. 33)**
- [ ] Tecla **=** no F9 durante a sessão: log `Experimental player ped: CREATE_PLAYER(slot N) -> player M` e `partner X is game player M`, ou a falha.
- [ ] O boneco do parceiro aparece, segue o parceiro e tem animações de jogador?
- [ ] Efeitos colaterais: HUD, câmera, radar, missões, o próprio personagem.
- [ ] Apertar **=** de novo e sair da sessão: volta ao NPC sem travar.

**Fase 2 (revs. 15–25, nunca validadas no jogo)**
- [ ] Blips dos parceiros (cores/nome), hora/clima iguais, arma na mão do parceiro.
- [ ] Spawn ao lado do host ao entrar (rua, prédio, carro).
- [ ] Animações: agachar, pular, nadar, ragdoll, mira (travada e livre).
- [ ] Fogo Amigo (tecla 9), revive (tecla 0) e respawn ao lado do parceiro com armas.
- [ ] Estrelas compartilhadas (crime do convidado, fuga, o host zera).
- [ ] Sirene, buzina, rádio de passageiro e dano visual no carro do parceiro.
- [ ] Cheat bloqueado (tecla -): vida, procurado, armas, carro e clima restaurados, com aviso amarelo (rev. 34).
- [ ] Cover do parceiro (rev. 34): ele se abriga e sai do cover igual na tela do outro.

**Polícia e explosões (rev. 37)**
- [ ] Com estrelas e o convidado longe do host: policiais a pé perto do convidado atiram **nele** (na tela do convidado ele toma dano; na do host, o policial mira a réplica). Log do convidado: `Step: host police fighting us`.
- [ ] Sem estrelas (fuga/zerou): os policiais param de atacar o convidado.
- [ ] Granada/molotov/RPG do convidado explode também no host (NPCs do host morrem); do host, explode no convidado. Logs `Step: explosion sent` / `Step: explosion reproduced`.
- [ ] Carro explodindo no mundo do host aparece explodindo no convidado (tipo 4 correto? fogo/molotov correto?).
- [ ] Fogo Amigo desligado: a explosão do parceiro não machuca; ligado, machuca.
- [ ] Nenhuma explosão em dobro ou em loop (eco), mesmo com várias ao mesmo tempo.
- [ ] Desempenho: sem queda de FPS com a detecção ligada (11 consultas por tick no host).

**Drive-by e portas (rev. 38)**
- [ ] Drive-by do parceiro (pistola/SMG no carro): na outra tela ele se inclina pela janela e mira para onde está mirando. Sem munição a réplica faz a animação? Nenhuma bala "fantasma" sai da réplica (ninguém toma dano duas vezes).
- [ ] O dano do drive-by continua valendo: NPCs/carros atingidos pelo atirador e, com Fogo Amigo, o parceiro.
- [ ] Ao descer do carro após um drive-by, o parceiro mira normalmente a pé (munição devolvida).
- [ ] Porta aberta pelo motorista (parado com a porta aberta, entrando/saindo) abre/fecha igual na réplica; capô e porta-malas também.
- [ ] Porta arrancada numa batida cai na réplica; porta só amassada **não** cai (confirma o significado de `IS_CAR_DOOR_DAMAGED`).
- [ ] Janela/para-brisa quebrado aparece quebrado na réplica (quais índices 0–5 são quais janelas?).

**Faróis e recarga (rev. 39)**
- [ ] À noite (20h–6h), o carro do parceiro aparece com farol aceso; de dia, apagado (`FORCE_CAR_LIGHTS` 2/0 funcionam?).
- [ ] Táxi: a luz de "livre" no teto bate com a do motorista.
- [ ] Recarga automática (esvaziar o pente): a réplica faz a animação de recarga quase junto.
- [ ] Recarga manual (tecla, pente pela metade): a réplica recarrega logo depois do fim da recarga real (atraso esperado). A réplica recarrega mesmo parada, sem mirar?

**Fase 3 (rev. 35)**
- [ ] Host inicia uma missão: logs `Host mission running: '<nome>'` nos dois PCs. O nome é o script da missão (ex.: `roman1`) ou outro script?
- [ ] Linha azul no convidado ("Host em missão") e no host ("Aperte Y para trazer os parceiros"); Y no host leva o convidado para o lado dele.
- [ ] Cutscene: `Host cutscene started.`; Y nos dois mostra 1/2 → 2/2 e a cutscene **pula**, e a missão segue sem travar (tela preta, script parado?).
- [ ] `GET_CUTSCENE_TIME` > 0 detecta todas as cutscenes? (cutscenes in-engine com câmera de script talvez não).
- [ ] Missão concluída ou falhada: volta ao free roam e a linha some.
- [ ] Launcher novo: pasta `%LOCALAPPDATA%\IV-COOP\save_backups\<data-hora>` criada a cada abertura, com no máximo 5.

**Fase 3 (rev. 36)**
- [ ] Missão concluída: log `Mission paid $N` no host e `Mission reward from the host: $N` no convidado; o dinheiro do convidado sobe N e a linha azul de recompensa aparece por ~6 s.
- [ ] Missão falhada: ninguém recebe nada. O valor é o certo quando o host gasta (ex.: compra arma) durante a missão?
- [ ] Início da missão com o convidado longe: log `Mission started: bringing far partners to the host` e o convidado aparece ao lado do host após a cutscene de abertura.
- [ ] Cutscene do host: o boneco do convidado **não** aparece na cutscene do host; no convidado, o boneco do host some e o convidado não toma dano. Tudo volta ao normal depois (visível, com colisão, dano normal).

## Próximos passos (desenvolvimento)
1. **Trazer o resto do netcode do GTA IV:**
   - ~~velocidade linear e angular dos carros~~ (revs. 31–32);
   - ~~peds por velocidade~~ descartado (o deslocamento a pé vem da animação);
   - 3a ~~parceiro como player ped via nativa `CREATE_PLAYER`~~ (rev. 33; removido em 2026-12-22: a nativa do CE só cria o jogador local);
   - **Etapa A (testada na rev. 54: falhou por falta da tarefa padrão; corrigida no código, falta testar no jogo antes da etapa B):** jogador de teste local pelo `CreatePlayer` interno + troca de contexto no `ProcessInput` (ver "Último passo"). Testar: anda, corre, pula, **escala**, **briga**, entra em carro com os controles repetidos?
   - **Etapa B (feita no código em 2026-12-22, falta testar no jogo a dois; ver "Último passo"):** mandar os quadros do pad pela rede e usar um jogador real por parceiro (slots 1–3), no lugar do ped NPC. Câmera: o movimento a pé é relativo à câmera; o parceiro precisa mandar o rumo da câmera dele.
2. Fase 2, restante:
   - ~~policiais do host atirando no convidado~~ (rev. 37, a pé; rev. 40, em carros);
   - ~~explosões~~ (rev. 37; falta o voo do projétil e a animação de arremesso);
   - ~~drive-by~~ (rev. 38, só visual); ~~portas e para-brisa~~ (rev. 38, carros de parceiros; falta tráfego espelhado e carros parados);
   - ~~faróis~~ (rev. 39, pelo horário; falta ligar/desligar manual, exige RE); ~~recarga~~ (rev. 39);
   - ~~barcos e helicópteros~~ (rev. 41, teste pendente);
   - pausa global (`global_pause`) e "missão só falha se todos caírem" (`mission_fail_only_when_all_dead`): regras existem, sem comportamento;
   - faróis do carro (não há getter de estado);
   - ~~efeito visual de tiro sem bala real~~ (rev. 40, traçante com dano 0);
   - ~~cover do parceiro~~ (rev. 34, teste pendente).
3. ~~Relay P2P/autenticação~~ despriorizado (ver o passo da rev. 34): só faz sentido se o relay sair da LAN do host.
4. ~~Primeiro commit no git~~ e ~~publicação open source~~ (2026-12-20, GitHub público, MIT). Commit e push a cada tarefa concluída.
5. **Fase 3, próximos passos** (depois de validar as revs. 35–36 no jogo):
   - checkpoint/marcador de missão: esperar todos no marcador antes de o host começar (`MissionSyncService::AllPlayersInMarker` já existe; falta detectar o marcador);
   - inimigos e alvos da missão no espelho do mundo (entidades de script do host);
   - objetivos/legendas do host (`MissionObjectiveSync`/`MissionSubtitleSync`, tipos 67/69): exige localizar o texto exibido (depuração com o jogo rodando);
   - ~~recompensa ao convidado~~ (rev. 36);
   - ~~convidado durante a cutscene do host~~ (rev. 36: escondido e protegido; teste pendente).
6. Seguir o roadmap do `MASTER_PROMPT.md` e do `docs/FEATURE_PARITY_MATRIX.md`.

## Pendências conhecidas
- **Trocar de skin em interior (até a rev. 62):** paredes somem e a porta não funciona; corrigido na rev. 63, falta testar no jogo.
- **A cópia corre a ~5 m/s quando o parceiro dispara a 7,4 m/s (até a rev. 63):** corrigido no código (o jogo dispara com toques repetidos, não segurando); falta testar no jogo.
- **Carro duplicado quando os dois disputam o volante (até a rev. 63):** corrigido no código; falta testar no jogo, a dois.
- **O jogo para em Alt+Tab:** a sessão continua, mas quem saiu fica parado e a cópia do carro volta ao lugar em ~5 s.
- **Etapa B, riscos a observar no teste a dois:** tarefas de mira/cobertura num jogador real (só foram usadas em pedestres); jogador real dirigindo o carro réplica com os próprios comandos; dano dobrado de soco num pedestre do host quando a mensagem chega antes do golpe; salvar o jogo com jogadores extras criados (o launcher copia os saves antes de abrir o jogo).
- **CT103 em DHCP (resolvido no roteador em 2026-12-21; feeds e relay funcionam pela URL pública):** mudou de endereço e o encaminhamento de portas do roteador ficou apontando para o antigo; feed e relay fora do ar. O endereço antigo já foi pego por outro aparelho, então **não** fixe o CT103 nele: aponte os encaminhamentos para o endereço novo e reserve-o no roteador (ver "Último passo").
- **Crash do host ao entrar um parceiro (rev. 25):** provavelmente resolvido (a guarda SEH da rev. 26 e a troca da nativa `0x6C321179` na rev. 27). Neste PC, como convidado, as entradas das revs. 29 e 30 seguiram normalmente; falta confirmar pelo log do lado do host.
- **Queda da sessão na rev. 30 (2026-12-20 01:03):** o convidado registrou `Lost connection to host` cerca de 3,5 min após entrar. Precisa do `ivcoop.log` do host.
- **Validação no motor RAGE:** o restauro das armas depende da transição de morte e controle da campanha. A fluidez no carro ainda precisa ser conferida com um passageiro em conexão real.
- **Cobertura do mundo:** o espelho usa as entidades carregadas e amostradas no GTA IV do host, com orçamento de rede por região. Se o host não tem entidades naquela área, a lista pode ficar vazia. Ainda falta ampliar a cobertura de interiores, IA e entidades de missão e validar o comportamento físico de veículos no jogo.
- O ENet é compilado com `enet_socket_send` renomeado (patch gerado pelo CMake em `build/.../enet_patched/`) + `src/net/enet_send_hook.c`. Se o ENet for atualizado, confira se o `string(REPLACE)` no `CMakeLists.txt` ainda encontra a função; ele aborta a configuração caso contrário.
- Builds publicadas **precisam** ser configuradas com `"-DIVCOOP_DEFAULT_RELAY=<IP_PUBLICO>:7788"`. O valor fica no cache do CMake em `build/`; se `build/` for apagado, configure de novo com esse parâmetro.
- `src/server/relay_main.cpp` (alvo `ivcoop_relay` do CMake) é legado e não é usado; o relay real é `src/server/ivcoop_relay.py`.
- Segurança: logs antigos do Antigravity em `%USERPROFILE%\.gemini\antigravity` contêm uma senha em texto puro de outra máquina da rede. Foi recomendado ao usuário trocá-la; não reutilize.

## Publicar uma revisão (resumo)
**Diretriz do usuário (2026-12-20):** ao concluir uma correção ou funcionalidade, publique a revisão no beta do Proxmox se o build e os testes internos passarem. Se algum teste falhar, corrija e repita as verificações antes de ativar o manifesto. Registre a verificação do download e deixe explícitos os testes no jogo que ainda estiverem pendentes.

1. Configure com `cmake --preset win32-release "-DIVCOOP_DEFAULT_RELAY=<IP_PUBLICO>:7788" "-DIVCOOP_RELEASE_VERSION=0.1.<N-1>-phase3-beta" "-DIVCOOP_RELEASE_REVISION=<N>"`, compile em Release e rode os testes. Sem a versão/revisão certas, o `publish_update.py` recusa o `.asi`.
2. `mkdir dist/proxmox/beta-revision-N` e copie para lá o `latest.json` da revisão N-1 (o script exige revisão maior).
3. `python tools/publish_update.py prepare --private-key .cache/ivcoop-publisher/signing/release-private.pem --version 0.1.<N-1>-phase3-beta --revision N --out-dir dist/proxmox/beta-revision-N`. Use a mesma versão embutida na etapa 1.
4. Envie com `scp` ao host e faça `pct push 103` primeiro do `.asi`, depois do `latest.json` como `.latest.next` seguido de `mv -T` (troca atômica) em `/srv/ivcoop-updates/beta/`.
5. Confira a assinatura e o SHA-256 pela URL pública. Registre a revisão no Histórico abaixo.

---

## Histórico (mais recente primeiro)
- 2026-12-22 — Claude — **Rev. 64 (`0.1.63-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.63-rev64` (asi `71e1a23e…`), `beta/v2/` e `beta/` (asi `59d04ceb…`); não testada no jogo.
- 2026-12-22 — Claude — Correções do teste da rev. 63: carro duplicado ao assumir o volante, cópia dispara na velocidade certa, posição em briga e depois de acidentes, saída do carro — build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0; não testado no jogo — não publicado.
- 2026-12-22 — Claude — Teste a dois da rev. 63 lido: volante confirmado no jogo; a cópia não dispara na velocidade máxima, não corrige a posição em briga e demora após acidentes; troca de skin em interior não foi testada — só leitura de logs, nenhum código mudado.
- 2026-12-22 — Claude — **Rev. 63 (`0.1.62-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.62-rev63` (asi `158ae1dd…`), `beta/v2/` e `beta/` (asi `683b16dc…`); não testada no jogo.
- 2026-12-22 — Claude — Troca de skin em interior: o jogador volta para a sala em que estava (paredes invisíveis e sem saída) — build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0; não testado no jogo — não publicado.
- 2026-12-22 — Claude — **Rev. 62 (`0.1.61-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.61-rev62` (asi `33632f2f…`), `beta/v2/` e `beta/` (asi `6e9ef705…`); não testada no jogo.
- 2026-12-22 — Claude — Correções do teste da rev. 61: volante da cópia, cópia atrasada segue o rastro do parceiro, detecção de preso pelo chão percorrido — build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0; não testado no jogo — não publicado.
- 2026-12-22 — Claude — Teste a dois da rev. 61 lido: carro na posição e inclinação certas, sem quedas; achada a causa do volante sempre à esquerda (eixo 92 enviado como botão); restam atraso a pé em escada, escalada atrasada e congelamentos no host — só leitura de logs e do executável, nenhum código mudado.
- 2026-12-22 — Claude — **Rev. 61 (`0.1.60-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.60-rev61` (asi `d9e772ea…`), `beta/v2/` e `beta/` (asi `9504500c…`); não testada no jogo.
- 2026-12-22 — Claude — 34 skins novas no F4 (Isaac Roth, dois pedestres, máfias irlandesa e albanesa, mais modelos das outras gangues), com nome e voz — build sem avisos, CTest 3×, 42 pytest, FSD 0; não testado no jogo — não publicado.
- 2026-12-22 — Claude — **Rev. 60 (`0.1.59-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.59-rev60` (asi `623c53c5…`), `beta/v2/` e `beta/` (asi `a81d903d…`); não testada no jogo.
- 2026-12-22 — Claude — Carro do parceiro: inclina nas ladeiras e recebe acelerador, freio e direção do motorista todo quadro; log de inclinação e pedais — build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0; não testado no jogo — não publicado.
- 2026-12-22 — Claude — Correções do teste a dois: câmera de andar do próprio jogo, tiro na cobertura visível, cópia volta ao banco, quedas só quando o parceiro cai, log de direção — build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0; não testado no jogo — não publicado.
- 2026-12-22 — Claude — 1º teste a dois da rev. 59 lido: jogadores reais nos dois PCs, carro sincronizado, sem crash; defeitos: afastamento a pé (até 8 m), tiro na cobertura invisível, motorista sai do carro com o ENTER do outro, cópia derrubada perto do carro — sem mudança de código.
- 2026-12-22 — Claude — Teste da rev. 59 lido (só o clone): sem crash, seguiu o caminho sem ser recolocado; escalada do clone e sessão a dois ainda não testadas — sem mudança de código.
- 2026-12-22 — Claude — **Rev. 59 (`0.1.58-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.58-rev59` (asi `de1674f6…`), `beta/v2/` e `beta/` (asi `0cb8e60d…`) — CTest 3×, exe real, 42 pytest, FSD 0; não testada no jogo.
- 2026-12-22 — Claude — **Etapa B: parceiro como jogador real movido por comandos da rede**, escalada que espera o muro, `GetPad` interceptada — build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0; não testado no jogo — não publicado.
- 2026-12-22 — Claude — Teste da rev. 58 lido: segue o caminho por portas, escada e prédio sem teleporte; defeitos na escalada (atraso), no ENTER ao sair do carro e na carona. Nenhum código alterado.
- 2026-12-22 — Claude — **Rev. 58 (`0.1.57-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.57-rev58` (asi `3f884eb0…`), Proxmox `beta/v2/` (mesmo) e `beta/` legado (`901ee623…`); launcher sem mudança. Build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0. Não testada no jogo.
- 2026-12-22 — Claude — **Correção de posição do jogador de teste** (`path_follower.hpp`): direcional reapontado para o caminho do jogador local 1 s antes; teleporte só se preso/longe. Não publicada, não testada no jogo. Build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- 2026-12-22 — Claude — Teste da rev. 57 em interiores lido: dentro funciona; removida a marcação periódica de cômodo (marcava na calçada). Falta correção de posição. Não publicado. Build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- 2026-12-22 — Claude — 1º teste da rev. 57 lido: sem erro; jogador de teste andou junto no carro do usuário; interior ainda não testado. Nenhum código alterado.
- 2026-12-22 — Claude — **Rev. 57 (`0.1.56-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.56-rev57` (asi `6b9770db…`), Proxmox `beta/v2/` (mesmo) e `beta/` legado (`9a1e5448…`); launcher sem mudança. Build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0. Não testada no jogo.
- 2026-12-22 — Claude — Jogador de teste some em interiores: passa a receber o cômodo do jogador local; cômodo e visibilidade no log. Não publicado, não testado no jogo. Build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- 2026-12-22 — Claude — **Teste da rev. 56 lido:** sem crash; jogador de teste escala, briga, entra/sai de carro e dirige. Nenhum código alterado. Aguardando o feedback do usuário.
- 2026-12-22 — Claude — **Rev. 56 (`0.1.55-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.55-rev56` (asi `d9b8d687…`), Proxmox `beta/v2/` (mesmo) e `beta/` legado (`8d76a404…`); launcher sem mudança. Build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0. Não testada no jogo.
- 2026-12-22 — Claude — **Teste da rev. 55 analisado:** jogador de teste anda, corre e pula; crash ao entrar em carro. Mudanças (não publicadas, não testadas no jogo): grupo do jogador, remoção em duas etapas, relatório de falha com registradores e chamadas. Build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- 2026-12-22 — Claude — **Rev. 55 (`0.1.54-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.54-rev55` (asi `4da659da…`), Proxmox `beta/v2/` (mesmo) e `beta/` legado (`62111f04…`); launcher sem mudança. Conteúdo: jogador de teste recebe a tarefa padrão. Build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0. Não testada no jogo.
- 2026-12-22 — Claude — **Jogador de teste corrigido** (não publicado, não testado no jogo): recebe a tarefa padrão a pé ao ser criado; removido a mais de 150 m; criação que falha no meio é desfeita. Relato do teste da rev. 54 confirmado pelo usuário. Build sem avisos, CTest 3×, exe real, 42 pytest, FSD 0.
- 2026-12-22 — Claude — **Teste da rev. 54 analisado pelos logs:** jogador de teste criado e lendo os controles, mas parado (falta a tarefa padrão que o `CREATE_PLAYER` do jogo entrega em `0xBB548E`); cai pelo chão com o jogador local a mais de ~250 m. Causas por análise estática, não confirmadas no jogo. Só documentação.
- 2026-12-22 — Claude — **Rev. 54 (`0.1.53-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.53-rev54` (latest; asi `c0cbff71…`, launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`2f914c33…`, com relay). Conteúdo: jogador de teste (F9 `=`) e `ivcoop-timeline.log`. Build sem avisos, CTest 3×, 42 pytest, FSD 0. **Não testada no jogo**; aguardando os dois logs do usuário.
- 2026-12-22 — Claude — **Protótipo etapa A + linha do tempo** (não publicado): jogador de teste (F9 `=`) = jogador 1 real do jogo, alimentado com os controles locais 1 s depois pela troca de contexto no `CPlayerPed::ProcessInput` (vtable +0x74); endereços por padrões em `ce_1_2_0_59.cpp`, conferidos no exe real (`IVCOOP_GTAIV_EXE`); experimento `CREATE_PLAYER` antigo removido. Log `ivcoop-timeline.log` segundo a segundo (controles, ações incl. escalada/briga, posições, parceiros × o que mandaram, carros, FPS, sessão). Achado: flag `Climbing` nunca é enviada. Build sem avisos, CTest 3×, 42 pytest, FSD 0; **não testado no jogo**. Arquivos: `src/game/player_peds.*`, `player_pad.hpp`, `timeline_record.hpp`, `src/common/logging/timeline.*`.
- 2026-12-22 — Claude — **Investigação: parceiro como player ped real** (análise estática do `GTAIV.exe` 1.2.0.59 com capstone, guiada pelo IV-Network). Resultado em `src/game/signatures/RESEARCH_player_peds_ce_1_2_0_59.md`: (1) o `CREATE_PLAYER` do CE ignora o índice e só cria o jogador local; com um jogador já existente usa ponteiro nulo → era a causa do access violation; (2) o motor mantém a tabela de 32 `CPlayerInfo`, a função `CreatePlayer(data, índice, modelo, flag)` (cria registro + `CPlayerPed` pela fábrica, sem virar local se `data` não for local), o `CPlayerPed::ProcessInput` no **mesmo slot +0x74 da vtable** que o IV-Network ganchava no 1.0.7, e o `CPad` global (2 pads, passo 0x3A84). Conclusão: o caminho do IV-Network/sa-coop (player ped + troca de contexto do pad no `ProcessInput`) é viável no 1.2.0.59. Plano: etapa A local (tecla de dev cria o jogador 1 com pad roteirizado: andar, escalar, socar), etapa B pad real pela rede. Nada executado no jogo; endereços só para orientação (o código deve derivá-los dos handlers com conferência de bytes). Riscos anotados (bytes de clone +0x218/+0x219, FindPlayerPed durante a troca, salvar com slots extras). Ferramentas: venv e scripts em scratchpad (não versionados). Aguardando o usuário para a etapa A.
- 2026-12-22 — Claude — Usuário (após rev. 53): ainda muito desync mesmo com a mesma taxa de atualização; parceiro não mostra animações (escalar, lutar), fica estático; pede conselho. Resposta (sem código): o limite é a arquitetura — parceiros são NPCs movidos por tarefas de IA a partir de posição/flags, então animações que não viram tarefa não existem. Recomendado: parar as correções pontuais e fazer uma investigação limitada de **parceiro como player ped real com controle emulado** (como sa-coop e IV-Network: `CPlayerInfo` + `CPlayerPed` + `CPad` por jogador, endereços a reencontrar no 1.2.0.59; hoje `CREATE_PLAYER` 0x335E3951 dá access violation), mais medição de desync (rastro de posições dos dois lados). Aguardando decisão do usuário.
- 2026-12-22 — Claude — **Rev. 53 (`0.1.52-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.52-rev53` (latest; asi `7d7b659b…`, launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`44248ebb…`, com relay). Conteúdo: relógio do jogo reiniciado (skin do host), motivo da espera no F4, passageiro protegido e cópia travada reposicionada. CTest falhou 1× (teste de wanted por tempo, já conhecido) e passou 3× em seguida. **Não testada no jogo.**
- 2026-12-21 — Claude — **Log do host recebido** (rev. 52, outro PC): 5× `Skin chosen` e nenhum `Skin worn`. Antes ele jogou ~10 min de **TLAD** como convidado (lá a skin funcionou: `Skin worn: M_Y_GANGELS_02`), e depois carregou o **GTA IV no mesmo jogo** e hospedou. Causa: o `GET_GAME_TIMER` recomeça do zero ao carregar episódio/save; `next_skin_try_ms_` (e `next_police_ms_`, `next_ammo_check_ms_`, `next_mission_vehicle_check_ms_`, `next_safe_record_ms_`, `explosion_shield_until_ms_`, `reload_until_ms_`) ficavam minutos à frente → a skin esperava até o relógio alcançar. Correção: `RageGameBridge::RestartGameClock` (relógio voltou > 1 s) zera esses prazos, `worn_skin_ = "PLAYER"` e o estado da voz (a skin escolhida é vestida de novo), log `Game timer restarted (... ms: another episode or a save was loaded)`. Build sem avisos, CTest 100% (3×), 42 pytest, FSD 0. **Não publicado, não testado no jogo.** Também no log do host: `Steam: a Steam call faulted; co-op through Steam is off for this game.` 16 s depois de o convidado sair (qual chamada não é registrada; pendente: nomear a chamada no log). Nada de trajetória no log do host para o desync da moto.
- 2026-12-21 — Claude — Usuário: o **host** (outro PC) não consegue trocar a skin, fica sempre Niko; o convidado troca. No log do convidado, `Player 1 now wears …` 8× (o host escolheu e o convidado viu a cópia dele trocar), então a escolha chega; o que falha é o `CHANGE_PLAYER_MODEL` local do host, por uma das esperas de `TickLocalSkin` (veículo, missão `GET_MISSION_FLAG`, controle desligado, morte/teleporte) ou porque o host roda uma revisão antiga (o handshake não informa a revisão do mod; a rev. 48 não vestia a skin do host). Sem o log do host não dá para saber. Feito: `IGameBridge::SkinWaitReason()` — o motivo da espera aparece no F4 (“Troca pendente: …”, chaves `menu.skin_pending`/`menu.skin_wait_*` nos dois idiomas) e no log (`Skin <MODELO> waiting: menu.skin_wait_…`), e “(vestida)” agora marca a skin realmente no personagem (antes marcava a escolhida). Build sem avisos, CTest 100% (3×), 42 pytest, FSD 0. **Não publicado, não testado no jogo.** Pedir ao host: a 1ª linha do `ivcoop.log` (revisão) e as linhas `Skin …`.
- 2026-12-21 — Claude — Rev. 52 testada (usuário **convidado, conectado pelo convite da Steam**: `Joining the host through Steam` → `Joined session as player 2`, P2P funciona; vozes das skins aplicadas, ver `Skin voice:` no log). Vídeo do desync (47 s, convidado na garupa da moto do host): a cópia da moto, numa curva para a Windmill St, abriu demais, subiu a calçada e entrou na parede da loja; o convidado foi derrubado (ragdoll) e a moto só voltou à rua quando a distância passou de 15 m (teleporte). Correções: (1) `RageGameBridge::ProtectLocalPassenger` — sentado numa cópia de veículo de parceiro (`Vehicle.replica`), `SET_CHAR_CAN_BE_KNOCKED_OFF_BIKE` (0x30C54CD2) e `SET_CHAR_WILL_FLY_THROUGH_WINDSCREEN` (0x6FC75ABD) desligados; religados ao sair (log `Riding in a partner's vehicle` / `Left the partner's vehicle`); (2) `ReplicaStuck` (`replica_motion.hpp`): cópia a ≥ 3 m do alvo que não se aproxima 0,5 m em 350 ms é reposicionada no alvo (antes só a 15 m). 223 nativas. Teste `TestReplicaStuck`. Build sem avisos, CTest 100% (3×), 42 pytest, FSD 0. **Não publicado, não testado no jogo.** Não resolvido: a causa de a cópia abrir na curva (a física da moto resiste à velocidade lateral imposta por `SetMoveSpeed`); sem o log do host não dá para comparar trajetórias.
- 2026-12-21 — Claude — **Rev. 52 (`0.1.51-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.51-rev52` (latest; asi `1c092917…`, launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`f7dd9c88…`, com relay). Conteúdo: voz da skin. **Não testada no jogo**; no log, `Skin voice:` por troca.
- 2026-12-21 — Claude — **Voz da skin**: `src/game/skin_voices.hpp` (tabela skin → voz por episódio; todos os nomes lidos dos arquivos de fala do jogo: `pc/audio/config/speech.dat`, `TLAD/.../EP1_SPEECH.DAT`, `TBoGT/.../EP2_SPEECH.DAT`; linha do episódio vence a geral; skin sem voz própria ou voz só de outro episódio → voz genérica do mesmo sexo `M_Y_BUSINESS_01`/`F_Y_BUSINESS_01`). `RageGameBridge::ApplySkinVoice` após a troca: `SET_LOCAL_PLAYER_VOICE` sempre que a voz foi mexida; `SET_LOCAL_PLAYER_PAIN_VOICE` só ao mudar de sexo (`PAIN_FEMALE_01`/`PAIN_MALE_01`); protagonista nunca tocado se nada mudou, e volta com `NIKO_NORMAL_1`/`JOHNNY_NORMAL_1`/`LUIS_NORMAL_1`. Log `Skin voice: <nome> (pain voice ...)`. Nativas novas (221): `SET_LOCAL_PLAYER_VOICE` 0x07092DC4, `SET_LOCAL_PLAYER_PAIN_VOICE` 0x1DDD0073. Teste `TestSkinVoices`. Build sem avisos, CTest 100% (3×), 42 pytest, FSD 0. **Não publicado, não testado no jogo**: não confirmado se esses nomes (bancos do speech.dat) são aceitos como voz do jogador; voz errada = personagem mudo. Se o protagonista ficar mudo/errado ao voltar, reiniciar o jogo restaura.
- 2026-12-21 — Claude — Estudo (sem código): voz da skin. A troca de modelo (`CHANGE_PLAYER_MODEL`) não troca a voz do jogador. Nativas candidatas no catálogo SC-CL: `SET_LOCAL_PLAYER_VOICE` (0x07092DC4), `SET_LOCAL_PLAYER_PAIN_VOICE` (0x1DDD0073), `SET_AMBIENT_VOICE_NAME` (0x426A4ED8). O `pc/audio/config/speech.dat` (único no jogo, em boa parte compactado) mostra nomes como `ROMAN_NORMAL_1`, `BRUCIE`, `JACOB_1`, `PACKIE_MCREARY_1`, `PLAYBOY`, `MICHELLE`, `M_Y_COP_WHITE`, `M_Y_SWAT_WHITE`, `PAIN_MALE_01..22`, `PAIN_FEMALE_01..14`, mas **nenhum** de TLAD/TBoGT (Johnny, Luis, Billy...). Não confirmado se são nomes de voz aceitos pela nativa. Aguardando decisão do usuário.
- 2026-12-21 — Claude — **Rev. 51 (`0.1.50-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.50-rev51` (latest; asi `a5159938…`, launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`64f896ed…`, com relay). Conteúdo: convite e conexão pela Steam (etapa 2). **Não testada no jogo**; no log, procurar `Steam:` nos dois PCs.
- 2026-12-21 — Claude — **Steam, etapa 2 (convite e conexão pela Steam)**. Transporte: `DatagramTunnel` (`src/net/datagram_tunnel.hpp`); peers de túnel aparecem ao ENet como `241.0.<slot>:1`; envio pelo `SendHook` (cai no relay quando não é túnel); recepção: o datagrama da Steam é reinjetado por loopback no próprio socket ENet com cabeçalho `IVTN`+segredo de 16 bytes+chave, e o intercept desembrulha (`Transport::AttachTunnel` no host, `ConnectThroughTunnel` no cliente, socket do cliente só em 127.0.0.1, MTU 1100 por causa do limite de 1200 bytes do P2P não confiável). Steam: `src/net/steam/steam_api.hpp` (tabela da flat API do `steam_api.dll` do jogo, SDK 1.46/1.47, + `CallbackBase` igual ao CCallbackBase), `steam_link.hpp` (interface), `steam_session.{hpp,cpp}`: lobby privado de 4 com `ivcoop`/`ivcoop_episode`/`ivcoop_token`, convite pelo overlay (`ActivateGameOverlayInviteDialog`), callbacks `GameLobbyJoinRequested` (333) e `P2PSessionRequest` (1202) registrados com `SteamAPI_RegisterCallback` e disparados pelo `SteamAPI_RunCallbacks` do próprio jogo (só enfileiram), sessão P2P aceita só para membros do lobby / o host do convite, `+connect_lobby <id>` na linha de comando; toda chamada sob mutex + SEH (falha desliga a Steam, jogo segue). Runtime: `SetSteamLink`, `InviteSteamFriends`, `TakeSteamJoin`, `JoinThroughSteam` (checa protocolo e episódio), `StartJoin` comum a JoinDirect/Reconnect; o lobby do convite fica após sair (para reconectar) e sai ao hospedar/aceitar outro. Menu F9 hospedando: linha da Steam e **8 = Convidar amigo da Steam**; textos `menu.steam_*`, `status.steam_*`, `error.steam_*`. A sonda da etapa 1 saiu (`steam_probe` removido). Testes: `TestSteamSession` (API falsa: lobby, membros, pedidos P2P, convite aceito, `+connect_lobby`, falha) e `TestSteamJoin` (host + convidado só por uma Steam falsa, estranho fora do lobby barrado, episódio/protocolo diferentes recusados). Build sem avisos, CTest 100% (3×), 42 pytest, FSD 0. **Não publicado, não testado no jogo** (não confirmado: overlay abrindo a janela de convite no GTA IV, callbacks do jogo chegando, P2P entre dois PCs). Limite: convite aceito antes do jogo carregar (menu inicial) se perde.
- 2026-12-21 — Claude — **Sonda Steam confirmada no jogo (rev. 50, PC do usuário)**: `session of AppID 12210; logged on: yes; overlay: yes; interfaces user/utils/matchmaking/networking/friends yes; private lobby: created and left (EResult 1)`. A sessão Steam do próprio GTA IV serve para lobby, convite pelo overlay e P2P. Convite pela Steam ainda **não existe** (só a sonda); próximo: etapa 2 (transporte Steam + "Convidar amigo da Steam"/aceitar convite).
- 2026-12-21 — Claude — **Rev. 50 (`0.1.49-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.49-rev50` (latest; asi `df92480e…`, launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`7c9f3896…`, com relay). Conteúdo: sonda Steam (etapa 1). **Aguardando a linha `Steam probe:` do `ivcoop.log` do usuário.**
- 2026-12-21 — Claude — **Steam, etapa 1 (sonda)**: `src/net/steam/steam_probe.{hpp,cpp}` (camada net). 10 s depois do jogo pronto, uma vez por início: acha o `steam_api.dll` que o jogo já carregou (`GetModuleHandle`, nunca carrega), vê se a Steam roda, se o jogo abriu sessão (`SteamAPI_GetHSteamUser`), AppID, login, overlay, interfaces (`SteamUser020`, `SteamUtils009`, `SteamMatchMaking009`, `SteamNetworking005`, `SteamFriends017`; versões do SDK 1.46/1.47 deduzidas do dll) e cria um **lobby privado** (sai na hora; resultado por `GetAPICallResult`, callback 513). Uma linha `Steam probe: ...` no `ivcoop.log`; não grava Steam ID nem nome. Chamadas sob SEH (falha = sonda para, jogo segue). Teste `TestSteamProbe` com Steam falsa. Build sem avisos, CTest 100% (3×), 42 pytest, FSD 0. **Não publicado, não rodado no jogo**: precisa de uma rev. para o usuário ler a linha `Steam probe:` do log.
- 2026-12-21 — Claude — Estudo (sem código): sa-coop usa Steam como "Spacewar" (AppID 480) via `coop\steam_api.dll` próprio + `ISteamNetworkingMessages` + lobby privado com convite. No GTA IV Steam isso não cabe: o `GTAIV.exe` já chama `SteamAPI_Init` com o próprio AppID do GTA IV (um AppID por processo). O `steam_api.dll` do jogo (FileVersion 5.53.33.78, SDK antigo) tem lobbies (`ISteamMatchmaking`), convite pelo overlay e P2P antigo com relay da Valve (`ISteamNetworking::SendP2PPacket`/`ReadP2PPacket`), mas não tem `ISteamNetworkingMessages`. Caminho proposto: transporte Steam usando a sessão Steam que o jogo já abriu (como GTA IV, não Spacewar). Aguardando decisão do usuário.
- 2026-12-21 — Claude — **Rev. 49 (`0.1.48-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.48-rev49` (latest; asi `d41fe4a7…`, launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`1c3df80b…`, com relay). Conteúdo: skin vestida na hora, com ou sem sessão. **Não testada no jogo.**
- 2026-12-21 — Claude — **Skin troca na hora** (decisão do usuário): a skin escolhida no F4 é vestida com ou sem sessão e continua após sair; volta ao protagonista só escolhendo `PLAYER` ("Protagonista") no F4. O aviso amarelo do F4 virou `menu.skin_save_warning` (salvar com outra skin grava ela no save). As condições de segurança da troca continuam (a pé, vivo, com controle, sem missão). `TestSkins` ajustado. Build sem avisos, CTest 100% (3×), 42 pytest, FSD 0. **Não publicado (rev. 48 ainda tem a regra antiga), não testado no jogo.**
- 2026-12-21 — Claude — Usuário perguntou se a skin do host não muda. Log (rev. 48, 20:00): `Skin chosen` 3× (Brucie, Little Jacob, Roman) **sem sessão aberta**, então nada foi vestido; é o comportamento previsto (skin só durante a sessão). Pendente decisão do usuário: vestir já fora da sessão ou manter só na sessão.
- 2026-12-21 — Claude — **Rev. 48 (`0.1.47-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.47-rev48` (latest; asi `f51984ee…`, launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`396a072a…`, com relay). Conteúdo: skin changer (F4). **Não testada no jogo.**
- 2026-12-21 — Claude — **Skin changer (F4)**: lista `skins` em `data/episodes/*.json` (IV 37, TLAD 55, TBoGT 55; todos conferidos no `peds.ide` do jogo base + do episódio; `PLAYER` = protagonista primeiro) gerada pelo CMake; `EpisodeGuard::Skins/IsSkinAllowed/SelectSkin` (a cópia de um parceiro com `PLAYER` continua no modelo padrão de parceiro). Menu F4 (`SessionMenu::ReadSkinPicker/DrawSkinPicker`): F4 abre, PageUp/PageDown escolhem, F4 veste e fecha; só lista modelos que existem no episódio (`IS_MODEL_IN_CDIMAGE`). Rede: `PlayerSkinChange` (tipo 20, já reservado; protocolo 5 mantido) cliente → host, host valida e reenvia o roster; quem recebe recria a cópia no modelo novo. Local: `RageGameBridge::TickLocalSkin` usa `CHANGE_PLAYER_MODEL` só a pé, com controle, vivo e **sem missão ativa** (o script da missão guarda o ped do jogador), mantendo armas/vida/colete; a skin vale só durante a sessão e volta ao protagonista ao sair (proteção do save). Textos `menu.skin*` + nomes `menu.skin.<MODELO>` em pt-BR/en-US. Nativas novas: `ADD_ARMOUR_TO_CHAR`, `SET_CHAR_DEFAULT_COMPONENT_VARIATION` (219). Teste `TestSkins` (manifesto, protocolo, troca no meio da sessão nos dois sentidos, volta ao protagonista). Build sem avisos, CTest 100% (3×), 42 pytest, FSD 0. **Não publicado, não testado no jogo** (não confirmado: `CHANGE_PLAYER_MODEL` com modelos IG_ e a volta para `player` nos episódios).
- 2026-12-21 — Claude — **Rev. 47 (`0.1.46-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.46-rev47` (latest; asi `f0ae3285…`, launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos) e `beta/` legado (`6ec80e73…`, com relay). Conteúdo: som dos tiros do parceiro (`FIRE_PED_WEAPON` para o alto), espelho do mundo a 20 Hz, taxa de giro das cópias medida em ≥ 40 ms (estável a 240 FPS). **Não testada no jogo.**
- 2026-12-21 — Claude — Usuário perguntou se a diferença de FPS (ele 240 Hz, parceiro 60 Hz) causa desync. Achado: a taxa de giro das cópias de veículos (`BlendReplicaCar`) era medida quadro a quadro com o timer em ms e ignorava quadros < 5 ms; a 240 FPS virava ruído/ficava parada. Agora é medida numa janela de ≥ 40 ms. As demais correções por quadro já usam suavização exponencial pelo tempo do quadro. Entrou na rev. 47.
- 2026-12-21 — Claude — Rev. 46 testada: "muito desync" e **o host não ouve os tiros do convidado**. Causa do som: a cópia do parceiro só desenhava o rastro com `FIRE_SINGLE_BULLET` sem dano, que não tem som. Estudo do sa-coop (`src/client/features/shots/Shots.cpp`): lá a cópia a pé é um player ped com controle emulado e dispara de verdade; no veículo cada bala é enviada e o som sai de `AudioEngine.ReportWeaponEvent`. Feito aqui: `ShowRemoteShot` também chama `FIRE_PED_WEAPON` (0x25BB7D67, nova nativa, 217 no total) com a arma da cópia (munição recarregada), **para o alto** (~70°) na direção da mira, para o som, o clarão e a reação dos NPCs, sem acertar nada (o dano real continua vindo dos eventos de dano). Só armas de bala (`ShotIntervalMs`). Lotes do espelho do mundo 10 → **20 Hz**. Build sem avisos, CTest 100% (2×), 42 pytest, FSD 0. **Não publicado, não testado no jogo** (não confirmado: se `FIRE_PED_WEAPON` dispara sem a cópia estar mirando, e se o braço vira para cima). Diagnóstico de fundo: os parceiros são NPCs movidos por tarefas de IA; o sa-coop usa player peds de verdade com controle emulado, e por isso compartilha tudo. Aqui `CREATE_PLAYER` falha (0x335E3951 dá access violation): resolver isso exige engenharia reversa do GTAIV.exe 1.2.0.59.
- 2026-12-21 — Claude — **Rev. 46 (`0.1.45-phase3-beta`) publicada** e verificada (assinatura + SHA pelas URLs públicas): GitHub `v0.1.45-rev46` (latest; asi `4cd2d81a…`, launcher-3 `ec53489c…` sem mudança), Proxmox `beta/v2/` (mesmos arquivos) e `beta/` legado (asi com relay, `271174ef…`). Conteúdo: espelho do mundo no presente + rotação extrapolada + moto com giro do piloto. As notas avisam que o launcher do GitHub precisa de `"relay"` no `update.local.json`. **Não testada no jogo.**
- 2026-12-21 — Claude — Usuário (convidado): "tudo está fora do lugar: NPC, veículo, tráfego, polícia, helicópteros". Causa principal: o espelho do mundo era mostrado **200 ms no passado** (`world_sync_.UpdateInterpolation(now, 200)`) + rede, com lotes a 10 Hz, e a rotação ficava parada fora das amostras; o sa-coop mostra as cópias no **presente** (`pos + vel*idade`, rotação girada pela velocidade angular). Mudado: atraso 0 no espelho do mundo, extrapolação até 350 ms (era 250), e `VehicleSnapshotBuffer` passa a girar a rotação ao extrapolar (velocidade angular enviada, ou estimada das duas últimas amostras, até 3 rad/s). Testes novos. Build sem avisos, CTest 100% (3×; o teste de wanted ~1626 falhou uma vez por tempo e passou nas reexecuções), 42 pytest, FSD 0. **Não publicado, não testado no jogo.** Pendências: lotes do mundo a 10 Hz (sa-coop ~30/s), polícia/helicópteros próprios do jogo do convidado não verificados.
- 2026-12-21 — Claude — Rev. 45 testada (usuário como convidado, via relay): conectou; **moto ainda desliza**. Estudo do sa-coop (`src/client/entities/vehicle/Vehicles.cpp` ~1020–1080, `StateAge.h`, `docs/ARCHITECTURE.md` ~1880–1911): a cópia é só física (`STATUS_PHYSICS`, sem IA), alvo extrapolado `pos + vel*idade` e rotação girada pela velocidade angular do dono, `MoveSpeed = vel + erro*4`, `TurnSpeed = velocidade angular do dono` + slerp da matriz a cada quadro, inclinação da moto copiada direto dos campos do `CBike` depois do passo de física, idade pelo relógio do remetente, 30 estados/s. Causa achada aqui: na rev. 45 a moto passou para o caminho de orientação completa de `BlendVehicleRotation`, que não tinha *feed-forward* da taxa de giro: numa curva a cópia ficava ~taxa×0,2 s atrás no rumo e andava de lado. Corrigido (giro do piloto somado ao eixo Z) + teste. Build/CTest/FSD ok; **não publicado, não testado no jogo**. Ainda não portado: extrapolação por idade, envio da velocidade angular real, cópia dos campos de inclinação do `CBike` do IV (offsets desconhecidos). Log do convidado: `IS_VEH_WINDOW_INTACT` (0x1D0B131A) ainda falha em algum modelo (desligada na sessão, sem crash).
- 2026-12-21 — Claude — "Não conecta mais": o usuário passou a usar o launcher **público** do GitHub (sem relay no `update.local.json`) e a asi v2 não tem relay embutido, então o log mostrou `Relay: disabled (none configured)` e entrada direta por IP de LAN (timeout). Correção local, fora do repo: acrescentado `"relay"` ao `update.local.json` do launcher do usuário em Downloads (backup no scratchpad; a auto-atualização preserva esse arquivo). Relay ativo no CT103 (UDP 7788). Cada parceiro com o pacote público precisa do mesmo (ou do pacote privado). **Não testado no jogo.**
- 2026-12-21 — Claude — Com autorização do usuário, `IV-COOP.exe` 2.1 (`3cf51302…`) enviado ao VirusTotal: **1/70**, só SecureAge ("Malicious", motor conhecido por acusar exe não assinado); Microsoft, Kaspersky, Avast, AVG, ESET, BitDefender, Norton/Symantec, McAfee, Malwarebytes e os demais limpos. Relatório: https://www.virustotal.com/gui/file/3cf51302e1ecf9aafb47c6ed74d665e22ce454da823b5ca8fbbcec3d9481d20a — se ainda acusar, é o launcher 2.0 antigo, o SmartScreen (falta de assinatura) ou o SecureAge.
- 2026-12-21 — Claude — Usuário relatou que o launcher "ainda" é acusado pelo antivírus. Verificado neste PC: o Defender não registrou nenhuma detecção desde as 16:06 (só o launcher 2.0, `Wacatac.B!ml`); com as definições 1.467.110.0 o zip `ec53489c…` e o `IV-COOP.exe` 2.1 (`3cf51302…`) do release rev. 45 saem limpos; o hash não existe no VirusTotal (nunca enviado). Falta saber qual antivírus, qual PC e qual aviso (pode ser o SmartScreen, por o exe não ser assinado). Nada foi alterado.
- 2026-12-21 — Claude — Rev. 45 (`0.1.44-phase3-beta`) publicada no GitHub (`v0.1.44-rev45`) e no Proxmox (`beta/`, `beta/v2/`), verificada pelas URLs públicas; launcher 2.1 sem mudança.
- 2026-12-21 — Claude — Moto réplica segue a inclinação do piloto (sem IA); missão com controle desligado conta como cutscene e o puxão espera o controle voltar; veículos extras ao lado do veículo da missão (moto 2, carro 1) para os parceiros — build/CTest/42 pytest/FSD; **não publicado, não testado no jogo** — `src/game/replica_motion.hpp`, `src/game/rage_game_bridge.*`, `src/game/game_bridge.hpp`, `src/game/signatures/native_ids.hpp`, `src/client/coop_runtime.*`, `tests/cpp/main_tests.cpp`.
- 2026-12-21 — Claude — Publicada **rev. 44** (`0.1.43-phase3-beta`, mod igual à rev. 43) com o **launcher 2.1 (revisão 3)** sem o falso positivo do Defender: GitHub `v0.1.43-rev44`, Proxmox `beta/`, `beta/v2/` e zip privado 2.1; feeds e auto-atualização 2 → 3 verificados pela URL pública; pacotes escaneados pelo Defender sem ameaças — `src/installer/ivcoop_launcher.py`, `dist/github/release-44/`, `dist/proxmox/beta-revision-44/`, `dist/proxmox/ivcoop-launcher-2.1.zip`.
- 2026-12-21 — Claude — Launcher 2.0 acusado como `Wacatac.B!ml` pelo Defender: falso positivo confirmado (bootloader oficial do PyInstaller + código igual ao fonte); build do launcher com recurso de versão, sem UPX e bootloader compilado localmente passa no Defender — pytest/FSD; **não publicado** — `tools/build_launcher.py`, `docs/AUTOUPDATE.md`.
- 2026-12-21 — Claude — Publicada **rev. 43** (`0.1.42-phase3-beta`): GitHub `v0.1.42-rev43` + Proxmox `beta/` e `beta/v2/`, os três verificados pela URL pública; Caddy do CT103 passou a servir o espelho `v2/` (antes 404) — `dist/github/release-43/`, `dist/proxmox/beta-revision-43/`, `dist/proxmox/feed/`, `/etc/ivcoop-updates/ivcoop-feed.caddy` (CT103).
- 2026-12-21 — Claude — Correções do teste da rev. 42: convidado reivindica o carro do tráfego ao começar a entrar (não depois de sentado); motorista das réplicas com tarefa de dirigir (fim da roda travada); drive-by visível (arma com munição, taxa de tiro 0; mira no carro conta como drive-by); espelho do mundo pelos pools do motor, mais próximos primeiro e polícia com prioridade; `IS_VEH_WINDOW_INTACT` fora de motos — build sem avisos/CTest/42 pytest/FSD; **não publicado, não testado no jogo** — `src/game/rage_game_bridge.*`, `src/game/rage_runtime.*`, `src/game/game_bridge.hpp`, `src/game/signatures/*`, `src/client/coop_runtime.cpp`, `tests/cpp/main_tests.cpp`.
- 2026-12-21 — Claude — Diagnóstico do erro de atualização no launcher: feed e relay ok dentro da LAN (200), mas o roteador encaminha para o endereço antigo do CT103, que agora pertence a outro aparelho; correção depende de mudar os encaminhamentos/reserva DHCP no roteador — nada alterado — `HANDOFF.md`.
- 2026-12-20 — Claude — Launcher 2.0 (vários feeds, relay pela config local, auto-atualização pelo manifesto), `.asi` lê o relay do launcher e avisa o launcher antigo, manifesto com `channel`/`launcher`; publicada **rev. 42** no GitHub (sem IP, verificado) e no Proxmox (canal antigo + espelho v2 + zip privado; não verificado: CT103 inacessível por troca de IP via DHCP) — build sem avisos/CTest/42 pytest/FSD — `src/client/dllmain.cpp`, `src/ui/session_menu.*`, `src/installer/ivcoop_update.py`, `src/installer/ivcoop_launcher.py`, `src/installer/ivcoop_selfupdate.py`, `src/installer/ivcoop_desktop.py`, `tools/publish_update.py`, `tools/build_launcher.py`, `tests/test_launcher.py`, `data/locales/*`, `docs/AUTOUPDATE.md`.
- 2026-12-20 — Claude — Fase 2: barcos (água cuida da altura/inclinação, âncora parado) e helicópteros (seguem o piloto no ar, hélice forçada) nas réplicas e no tráfego espelhado, sem mudar o protocolo; README em inglês (`README.pt-BR.md` com o original). Publicada **rev. 41** (`0.1.40-phase3-beta`). Build/CTest/35 pytest/FSD, assinatura/SHA pela URL pública ok; commit e push; **não testado no jogo** — `src/game/replica_motion.hpp`, `src/game/rage_game_bridge.cpp`, `src/game/signatures/native_ids.hpp`, `tests/cpp/main_tests.cpp`, `README.md`, `README.pt-BR.md`, `dist/proxmox/beta-revision-41/`.
- 2026-12-20 — Claude — Projeto publicado como open source em github.com/diegoredi/iv-coop (público): licença MIT, `CONTRIBUTING.md`, seções de contribuição/licença/aviso no README; autor dos commits trocado pelo e-mail noreply do GitHub — pytest 35/FSD ok (só documentos) — `LICENSE`, `CONTRIBUTING.md`, `README.md`.
- 2026-12-20 — Claude — IPs, usuário root, caminho pessoal e modelo do roteador trocados por marcadores nos documentos versionados; valores reais em `.cache/ivcoop-publisher/servers.local.md`; commit inicial refeito sem eles — pytest 35/FSD ok (só documentos mudaram) — `HANDOFF.md`, `docs/RELAY.md`.
- 2026-12-20 — Claude — Primeiro commit no git (estado da rev. 40, 124 arquivos; sem segredos nem binários, conferido) — sem push — repositório inteiro.
- 2026-12-20 — Claude — `rage_game_bridge.cpp` reconstruído a partir dos transcripts (maioria verbatim; algumas funções reescritas, listadas no "Último passo") + Fase 2: polícia em carros (perseguição, drive-by, descer e atacar; drive-by do policial espelhado no convidado) e traçante do tiro do parceiro. Publicada **rev. 40** (`0.1.39-phase3-beta`). Build/CTest/35 pytest/FSD, assinatura/SHA pela URL pública ok; **não testado no jogo (precisa de teste geral)** — `src/game/rage_game_bridge.*`, `src/game/signatures/native_ids.hpp`, `dist/proxmox/beta-revision-40/`, `dist/proxmox/feed/`.
- 2026-12-20 — Claude — INCIDENTE: `src/game/rage_game_bridge.cpp` zerado por um script de edição durante a rev. 40 (polícia em carros + efeitos de tiro); nenhuma cópia encontrada; rev. 39 publicada intacta; o usuário escolheu reescrever — `src/game/rage_game_bridge.cpp` (0 bytes), `src/game/rage_game_bridge.hpp`, `src/game/signatures/native_ids.hpp`.
- 2026-12-20 — Claude — Fase 2: faróis (noite pelo relógio do motorista + luz de táxi; réplica com `FORCE_CAR_LIGHTS`/`SET_TAXI_LIGHTS`) e recarga (pente vazio/pente que cresceu → flag `Reloading`; réplica com `SET_AMMO_IN_CLIP 0`). Protocolo 5 mantido (compatível com a rev. 38). Publicada **rev. 39** (`0.1.38-phase3-beta`). Build/CTest/35 pytest/FSD, assinatura/SHA pela URL pública ok; **não testado no jogo** — `src/common/protocol/messages.*`, `src/features/vehicle_sync/vehicle_sync_service.*`, `src/game/game_bridge.hpp`, `src/game/rage_game_bridge.*`, `src/game/signatures/native_ids.hpp`, `src/client/coop_runtime.cpp`, `tests/cpp/main_tests.cpp`, `dist/proxmox/beta-revision-39/`, `dist/proxmox/feed/`.
- 2026-12-20 — Claude — Fase 2: drive-by visual (`IS_PED_DOING_DRIVEBY` → flag `DriveBy`; réplica com `TASK_DRIVE_BY` e arma sem munição) e portas/janelas do carro do parceiro (máscaras no `VehicleSnapshot`, `OPEN/SHUT_CAR_DOOR`, `BREAK_CAR_DOOR`, `SMASH_CAR_WINDOW`). Protocolo 5. Publicada **rev. 38** (`0.1.37-phase3-beta`). Build/CTest/35 pytest/FSD, assinatura/SHA pela URL pública ok; **não testado no jogo** — `src/common/types.hpp`, `src/common/protocol/messages.*`, `src/features/vehicle_sync/vehicle_sync_service.*`, `src/game/game_bridge.hpp`, `src/game/rage_game_bridge.*`, `src/game/signatures/native_ids.hpp`, `src/client/coop_runtime.cpp`, `tests/cpp/main_tests.cpp`, `dist/proxmox/beta-revision-38/`, `dist/proxmox/feed/`.
- 2026-12-20 — Claude — Fase 2: policiais a pé do host atacam o parceiro mais próximo (`TASK_COMBAT` no host e no convidado, alvo no espelho); explosões detectadas por busca binária (`IS_EXPLOSION_IN_SPHERE/AREA`), enviadas e reproduzidas com `ADD_EXPLOSION`, sem eco e com escudo com Fogo Amigo desligado; invencibilidade unificada. Protocolo 4. Publicada **rev. 37** (`0.1.36-phase3-beta`). Build/CTest/35 pytest/FSD, assinatura/SHA pela URL pública ok; **não testado no jogo** — `src/common/types.hpp`, `src/common/protocol/*`, `data/protocol/packets.json`, `src/game/game_bridge.hpp`, `src/game/rage_game_bridge.*`, `src/game/signatures/native_ids.hpp`, `src/client/coop_runtime.*`, `tests/cpp/main_tests.cpp`, `dist/proxmox/beta-revision-37/`, `dist/proxmox/feed/`.
- 2026-12-20 — Claude — Fase 3: recompensa da missão do host repassada aos convidados (`STORE_SCORE`/`ADD_SCORE`, `MissionRewardSync`), chamada automática dos parceiros no início da missão, parceiros escondidos e convidado invencível durante a cutscene do host. Publicada **rev. 36** (`0.1.35-phase3-beta`). Build/CTest/35 pytest/FSD, assinatura/SHA pela URL pública ok; **não testado no jogo** — `src/common/protocol/messages.*`, `src/game/signatures/native_ids.hpp`, `src/game/game_bridge.hpp`, `src/game/rage_game_bridge.*`, `src/client/coop_runtime.*`, `src/client/dllmain.cpp`, `src/ui/session_menu.*`, `data/locales/*`, `tests/cpp/main_tests.cpp`, `dist/proxmox/beta-revision-36/`, `dist/proxmox/feed/`.
- 2026-12-20 — Claude — Início da Fase 3: estado de missão/cutscene do host (`GET_MISSION_FLAG`, `GET_CUTSCENE_TIME`, script mais novo), voto para pular cutscene e "venham até mim" na tecla Y, linha de missão no HUD, backup de saves por sessão no launcher (bloqueia o jogo se falhar). Publicada **rev. 35** (`0.1.34-phase3-beta`). Build/CTest/35 pytest/FSD, assinatura/SHA ok; launcher reempacotado (entrega manual); **não testado no jogo** — `src/common/protocol/messages.*`, `src/game/signatures/*`, `src/game/rage_runtime.*`, `src/game/rage_game_bridge.*`, `src/game/game_bridge.hpp`, `src/client/coop_runtime.*`, `src/client/dllmain.cpp`, `src/ui/session_menu.*`, `src/installer/ivcoop_installer.py`, `src/installer/ivcoop_launcher.py`, `data/locales/*`, `tests/`, `dist/proxmox/beta-revision-35/`, `dist/proxmox/ivcoop-launcher.zip`.
- 2026-12-20 — Claude — Testes pendentes consolidados; desfazer completo de cheats (armas, carro gerado, clima); cover do parceiro (assinatura confirmada no handler); relay P2P analisado e despriorizado. Publicada **rev. 34** (`0.1.33-phase2-beta`). Build/CTest/33 pytest/FSD, 174 nativas conferidas, assinatura/SHA ok; **não testado no jogo** — `src/game/rage_game_bridge.*`, `src/game/signatures/native_ids.hpp`, `HANDOFF.md`, `dist/proxmox/beta-revision-34/`.
- 2026-12-20 — Claude — Experimento 3a: parceiros como player peds via `CREATE_PLAYER` (opção local, tecla = no F9, padrão desligado; esconde e reusa porque não há como apagar um player). Publicada **rev. 33** (`0.1.32-phase2-beta`). Build/CTest/33 pytest/FSD, assinatura/SHA ok; **não testado no jogo** — `src/game/rage_game_bridge.*`, `src/game/game_bridge.hpp`, `src/game/signatures/native_ids.hpp`, `src/client/coop_runtime.*`, `src/client/dllmain.cpp`, `src/ui/session_menu.*`, `src/ui/overlay_manager.hpp`, `data/locales/*`, `tests/cpp/main_tests.cpp`, `dist/proxmox/beta-revision-33/`.
- 2026-12-20 — Claude — `CPhysical::SetTurnSpeed` identificado (`0xB26060`, via `SET_OBJECT_INITIAL_ROTATION_VELOCITY`) e derivado em tempo de execução; rotação dos carros réplica por velocidade angular; pesquisa de `CREATE_PLAYER`/`CPad` para animações como no online. Publicada **rev. 32** (`0.1.31-phase2-beta`). Build/CTest/33 pytest/FSD, replay offline do resolvedor, assinatura/SHA ok; **não testado no jogo** — `src/game/signatures/*`, `src/game/rage_runtime.*`, `src/game/replica_motion.hpp`, `src/game/rage_game_bridge.cpp`, `tests/cpp/main_tests.cpp`, `dist/proxmox/beta-revision-32/`, `dist/proxmox/feed/`.
- 2026-12-20 — Claude — Engenharia reversa de `CPhysical::SetMoveSpeed` e dos pools no CE 1.2.0.59 (derivação em tempo de execução pelos handlers de nativas); carros réplica com blending de física no estilo do online do GTA IV; diagnóstico do espelho de NPCs. Publicada **rev. 31** (`0.1.30-phase2-beta`). Build/CTest/33 pytest/FSD, assinatura/SHA e replay offline do resolvedor contra o exe ok; **não testado no jogo** — `src/game/signatures/ce_1_2_0_59.*`, `src/game/rage_runtime.*`, `src/game/replica_motion.hpp`, `src/game/rage_game_bridge.*`, `src/game/game_bridge.hpp`, `src/client/coop_runtime.*`, `tests/cpp/main_tests.cpp`, `dist/proxmox/beta-revision-31/`, `dist/proxmox/feed/`.
- 2026-12-20 — Claude — Validado o HANDOFF contra feed, artefatos, cache do CMake, plugin instalado, serviços do CT103 e logs do jogo. Build reproduz o SHA da rev. 30; CTest/33 pytest/FSD ok. Corrigidas as pendências desatualizadas e registrada a queda da sessão da rev. 30 — `HANDOFF.md`.
- 2026-12-20 — Codex — Publicada a rev. 30 com autoridade do host sobre a lista de entidades e correção física de veículos. Build Win32, CTest, 33 pytest, FSD, teste com dois convidados simulados no relay público e atualização 29 → 30 via HTTPS verificados. Teste visual no GTA IV pendente — `src/common/`, `src/net/`, `src/client/`, `src/features/`, `src/game/`, `tests/cpp/`, `dist/proxmox/beta-revision-30/`, `HANDOFF.md`.
- 2026-12-20 — Codex — Implementada a câmera de salto compartilhada e publicada a rev. 29 no beta do CT103 após build Win32, CTest, 33 pytest e FSD. Atualização 28 → 29, assinatura e SHA-256 verificados via HTTPS em ambiente isolado. Publicação após testes registrada como diretriz permanente. GTA IV pelo relay pendente — `src/common/`, `src/game/`, `src/client/`, `src/features/player_sync/`, `src/net/`, `tests/cpp/`, `dist/proxmox/beta-revision-29/`, `HANDOFF.md`.
- 2026-12-20 — Codex — Protegida a entrada em carros espelhados, adicionadas detecção de mira livre e tarefa de andar mirando, e preservadas as entidades em pausa com amostragem de tráfego ampliada — candidata local rev. 29, build Win32/CTest/33 pytest/FSD passaram, GTA IV pelo relay pendente — `src/game/`, `src/client/`, `src/features/`, `src/net/`, `tests/cpp/`, `HANDOFF.md`.
- 2026-12-20 — Codex — Publicada a rev. 28 no beta do CT103 e atualizado o espelho local — build Win32, CTest, 33 pytest, FSD, assinatura e SHA-256 via HTTPS verificados. Atualização 27 → 28 e nova consulta verificadas em pasta isolada. GTA IV pelo relay pendente — `dist/proxmox/beta-revision-28/`, `dist/proxmox/feed/`, `HANDOFF.md`.
- 2026-12-20 — Codex — A rev. 28 passou a manter a mesma identidade de tráfego no host e convidados ao roubar, conduzir e devolver o carro. O espelho passou a usar os dados disponíveis por área — build Win32/CTest/33 pytest/FSD passaram; GTA IV pendente — candidata local rev. 28, `src/common/`, `src/client/`, `src/game/`, `src/features/world_sync/`, `tests/cpp/`.
- 2026-12-20 — Codex — Investigados os trancos a pé/de carro e o veículo que desaparecia ao ser roubado pelo convidado. Ajustados o envio de poses, as tarefas de corrida, a correção de velocidade e a transferência local do veículo ambiente — candidata local rev. 28, build Win32/CTest/33 pytest/FSD passaram; teste no GTA IV pendente — `src/game/`, `src/features/player_sync/`, `tests/cpp/`, `HANDOFF.md`.
- 2026-12-19 — Codex — Revisado o fluxo do host para convidados na rev. 27, incluindo movimento, veículos, NPCs, ambiente e papel do relay — leitura de código e documentação, sem execução do GTA IV — `HANDOFF.md`.
- 2026-12-19 — Codex — Publicada a rev. 27 no beta do CT103 e atualizado o espelho local — build Win32, CTest, 33 pytest, FSD, assinatura e SHA-256 via HTTPS verificados. Atualização 26 → 27 e nova consulta verificadas em pasta isolada. Testes no GTA IV pendentes — `dist/proxmox/beta-revision-27/`, `dist/proxmox/feed/`, `HANDOFF.md`.
- 2026-12-19 — Codex — Substituída a nativa que falhava no respawn, corrigida a ativação e divisão em lotes do espelho de NPCs, suavizadas as correções de veículos e evitadas cópias de buffers por frame — build Win32, CTest, 33 pytest e FSD ok; execução no GTA IV pendente — `src/game/`, `src/client/`, `src/features/`, `tests/cpp/`, candidata local rev. 27, feed permanece na rev. 26.
- 2026-12-19 — Codex — Conferidos o relay, a rev. 26 ativa e a rev. 12 arquivada. Espelho local atualizado e README alinhado ao relay. Log existente da rev. 26 registra spawn via relay, falha isolada em `0x6C321179` e continuidade do host — CTest/33 pytest/FSD, assinatura/SHA-256 e serviço UDP verificados. Sem nova publicação ou teste no GTA IV por este agente — `HANDOFF.md`, `README.md`, `dist/proxmox/feed/`.
- 2026-12-19 — Claude — Diagnóstico do crash do host ao entrar um parceiro:
  - Código: guarda SEH em `rage_runtime.cpp`, reinstalação e reentrada do filtro de crash em `dllmain.cpp`, marcos `TraceOnce` em `coop_runtime.*`.
  - Publicada **rev. 26** (`0.1.25-phase2-beta`).
  - Verificação: build/ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — usuário — Teste no jogo (rev. 25): o host crasha quando o parceiro entra. O log para em `Sent spawn point…` e não houve crash log.
- 2026-12-19 — Claude — Fase 2: dano dos clientes nos NPCs espelhados, ragdoll, política de cheats:
  - Código: `messages.*` (`WorldDamageMsg`, `CheatNoticeMsg`), `packet_types.hpp`, `game_bridge.hpp`, `rage_game_bridge.*`, `coop_runtime.*`, menu (tecla -, faixa de aviso), locales, `TestWorldDamageAndCheats`.
  - Também: entrada no carro do parceiro com F pela porta livre mais próxima (sem roubar o motorista).
  - Publicada **rev. 25** (`0.1.24-phase2-beta`).
  - Verificação: build/ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — Claude — Versão do mod visível no jogo:
  - Código: cabeçalho do F9 + faixa de carregamento (`session_menu.*`, `dllmain.cpp`, locales); `IVCOOP_RELEASE_VERSION`/`IVCOOP_RELEASE_REVISION` (`CMakeLists.txt`); trava de marcador no `tools/publish_update.py` + teste em `tests/test_launcher.py`.
  - Publicada **rev. 24** (`0.1.23-phase2-beta`).
  - Verificação: build/ctest/pytest/FSD ok; **não verificado no jogo**.
- 2026-12-19 — Claude — Espelho do tráfego/pedestres/polícia do host (v1):
  - Código: `WorldEntityBatchMsg` (`messages.*`); slice `features/world_sync` (`WorldSyncService`); bridge (`CollectWorldEntities`/`SetWorldMirror`/`ApplyWorldEntity`/`RemoveWorldEntity`, `DriveReplicaCar`); runtime (`TickWorldMirror`); `TestHostWorldMirror`.
  - Publicada **rev. 23** (`0.1.22-phase2-beta`).
  - Verificação: build/ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — Claude — Extras do carro, procurado compartilhado, mira do parceiro:
  - Código: `messages.*` (`WantedLevelMsg`), `game_bridge.hpp`, `rage_game_bridge.*`, `coop_runtime.*`, testes.
  - Publicada **rev. 22** (`0.1.21-phase2-beta`).
  - Verificação: build/ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — Claude — Revive:
  - Código: `game_bridge.hpp`, `rage_game_bridge.*`, `coop_runtime.*`, menu F9 tecla 0 (`session_menu.*`, `dllmain.cpp`); 5 nativas novas (100 no total); `TestRevive`.
  - Publicada **rev. 21** (`0.1.20-phase2-beta`).
  - Verificação: build/ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — Claude — Suavidade da rede:
  - Código: `RemoteClock` (`snapshot_buffer.*`) usado em `player_sync_service.*` e `vehicle_sync_service.*`; 20 Hz → ~30 Hz (`types.hpp`); `TestRemoteClock`.
  - Publicada **rev. 20** (`0.1.19-phase2-beta`).
  - Verificação: build/ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — Claude — Fase 2, bloco 2A:
  - Código: Fogo Amigo + dano entre jogadores + vida/colete; `PlayerDamageEventMsg` (`messages.*`); bridge (`SetFriendlyFire`/`TakeDamageDealtTo`/`ApplyDamageToLocalPlayer`); runtime (`ToggleFriendlyFire`, roteamento validado); menu F9 tecla 9 + vida na lista (`session_menu.*`, `overlay_manager.hpp`, `dllmain.cpp`, locales `menu.state_on/off`, `menu.health`); 8 nativas novas (95 no total); `TestFriendlyFire`.
  - Publicada **rev. 19** (`0.1.18-phase2-beta`).
  - Verificação: build/ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — Claude — Fase 1 concluída:
  - Código: animações básicas, entrada/saída animada, carro remoto suave (`rage_game_bridge.*`); crash logger (`dllmain.cpp`, `log.*`); 10 nativas novas conferidas no catálogo (87 no total); teste do ring buffer do log.
  - Publicada **rev. 18** (`0.1.17-phase2-beta`).
  - Verificação: build/ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — Claude — Corrigido "não vejo o carro do parceiro / animação travada":
  - Código: sync de qualquer veículo por hash (`episode_guard.*`, `rage_game_bridge.*`, `coop_runtime.cpp`); `UpdateRemotePed` reescrito (snap por divergência, heading só parado, tarefa de andar menos reemitida); testes em `tests/cpp/main_tests.cpp`.
  - Publicada **rev. 17** (`0.1.16-phase2-beta`).
  - Verificação: ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — usuário — Teste no jogo (rev. 16): problemas de sincronização, carro do parceiro invisível, animações travadas.
- 2026-12-19 — Claude — Spawn do parceiro ao lado do host ao entrar:
  - Código: `SpawnPointMsg`/`PlayerSpawnPoint` (`messages.*`, `packet_types.hpp`); bridge (`ReadSpawnPointNearLocalPlayer`/`TeleportLocalPlayer` em `game_bridge.hpp`, `rage_game_bridge.*`); runtime (`coop_runtime.*`); teste em `tests/cpp/main_tests.cpp`; 13 nativas novas conferidas no catálogo (77 no total).
  - Publicada **rev. 16** (`0.1.15-phase2-beta`).
  - Verificação: ctest/pytest/FSD ok; **não testado no jogo**.
- 2026-12-19 — Claude — Fase 2, bloco 1:
  - Código: `WorldEnvironmentMsg` (`messages.*`); bridge (`game_bridge.hpp`, `rage_game_bridge.*`: blips, armas, hora/clima); runtime (`coop_runtime.*`); `EpisodeGuard::IsWeaponAllowed` gerado dos manifests (`CMakeLists.txt`, `episode_guard.*`); `data/episodes/tlad.json` ganhou `WEAPON_EPISODIC_7/8` (Auto 9mm, Pipe Bomb); 15 nativas novas conferidas no catálogo.
  - Publicada **rev. 15** (`0.1.14-phase2-beta`).
  - Verificação: ctest/pytest/FSD ok, e2e do relay ok; **não testado no jogo**.
- 2026-12-19 — usuário — **Teste no jogo: 2º jogador conectou via relay (rev. 14).**
- 2026-12-19 — Claude — Relay refeito para **porta única UDP 7788** (protocolo v2: REGISTER/JOIN/DATA/UNREGISTER), porque o roteador do host não aceita faixas. No host, clientes viram peers ENet virtuais `240.0.<cid>:1` via `ENetHost::intercept` + gancho em `enet_socket_send` (`src/net/enet_send_hook.*`, patch no `CMakeLists.txt`). O cliente envia JOIN no `Transport::Connect`. Relay v2 implantado no CT103; publicada **rev. 14** (`0.1.13-phase1-beta`) — pytest 32 ok (e2e host + 2 amigos), ctest/FSD ok, e2e contra o CT103 via LAN e via IP público ok, assinatura/SHA ok; **não testado com amigo externo nem no jogo** — `src/server/ivcoop_relay.py`, `src/net/transport.*`, `tests/test_relay.py`, `tests/cpp/main_tests.cpp`, `docs/RELAY.md`, `deploy/proxmox/ivcoop-relay.service`, `dist/proxmox/beta-revision-14/`.
- 2026-12-19 — Claude — Relay UDP estilo TURN: servidor `src/server/ivcoop_relay.py` + `deploy/proxmox/ivcoop-relay.service` (ativo no CT103), host via `ENetHost::intercept` em `src/net/transport.*`, invite/menu/locales em `coop_runtime.*`, `session_service.*`, `dllmain.cpp`, `session_menu.cpp`, `overlay_manager.hpp`, `data/locales/*`; flag CMake `IVCOOP_DEFAULT_RELAY`; docs `docs/RELAY.md`. Publicada **rev. 13** (`0.1.12-phase1-beta`) — pytest 32 ok (incl. e2e local), ctest/FSD ok, e2e contra o CT103 pela LAN ok, assinatura/SHA da rev. 13 ok pela URL pública; **não testado pela internet (portas ainda não redirecionadas) nem no jogo** — `dist/proxmox/beta-revision-13/`.
- 2026-12-19 — Claude — Analisadas opções para conectar sem abrir portas (relay, hole punching, UPnP, VPN); recomendado relay estilo TURN no Proxmox — só análise, nenhum código — `HANDOFF.md`.
- 2026-12-19 — Claude — Criado `HANDOFF.md` + regra de atualização obrigatória em `AGENTS.md` e na skill — revisão de texto apenas — `HANDOFF.md`, `AGENTS.md`, `.agents/skills/gtaiv-coop-dev/SKILL.md`.
- 2026-12-19 — Claude — Publicada **rev. 12** (`0.1.11-phase1-beta`) no CT103 — assinatura e SHA verificados pela URL pública; **não testada no jogo** — `dist/proxmox/beta-revision-12/`.
- 2026-12-19 — Claude — Adicionado log de diagnóstico `ivcoop.log` (pasta do GTA IV ou `%LOCALAPPDATA%\IV-COOP`; mantém `ivcoop.previous.log`) com o motivo detalhado das falhas de conexão (timeout sem UDP vs. sem handshake, rejeição com versões, bind de porta, convite inválido), interfaces/IP anunciado e falhas de hook — build Win32 sem warnings, ctest/FSD/pytest ok — `src/common/logging/log.*`, `src/client/dllmain.cpp`, `src/client/coop_runtime.cpp`, `src/net/transport.cpp`, `src/game/rage_runtime.cpp`, `tests/cpp/main_tests.cpp`, `CMakeLists.txt`.
- 2026-12-19 (antes) — agentes anteriores (Antigravity/Gemini, sem registro detalhado) — Fase 1 de sessão/sync de jogador e veículos, instalador/launcher/auto-update, feed no Proxmox; **revisões 1 a 11** publicadas (última: rev. 11 `0.1.10-phase1-beta`) — ver `dist/proxmox/beta-revision-*`.
