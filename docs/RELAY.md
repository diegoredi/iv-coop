# Relay UDP do IV-COOP (jogar sem liberar portas)

Com o relay, nenhum jogador precisa redirecionar portas nem criar regra no firewall. O host e os amigos só fazem conexões UDP **de saída** para o servidor, e roteadores e o Windows Firewall permitem isso por padrão. Funciona também atrás de CGNAT. No servidor, basta **uma única porta UDP (7788)** redirecionada.

## Como funciona (porta única)
1. **Hospedar:** o host envia `REGISTER(token)` ao relay pela porta `7788`, usando o próprio socket ENet. O código de convite passa a apontar para `IP_do_relay:7788` + token.
2. **Entrar:** o amigo envia `JOIN(token)` pelo socket ENet dele e depois conecta o ENet normalmente no mesmo endereço. O relay dá a ele um id (`cid`).
3. **Amigo → host:** o relay repassa o datagrama ENet cru ao host como `DATA(cid, bytes)`.
4. **Host → amigo:** o host manda `DATA(cid, bytes)` e o relay entrega os bytes crus ao amigo.
5. **No host, cada amigo vira um peer ENet virtual** (`240.0.<cid>:1`, faixa reservada que nunca é roteada):
   - o `ENetHost::intercept` desembrulha o `DATA` recebido;
   - um gancho no `enet_socket_send` embrulha o que vai para esses peers. O gancho é feito no build: o CMake renomeia o `enet_socket_send` original para `enet_socket_send_raw`, e [`src/net/enet_send_hook.c`](../src/net/enet_send_hook.c) assume o nome.
6. **Fallback:** se o relay não responder em 6 s, o convite volta para o IP direto do host, e o jogo continua tentando falar com o relay em segundo plano. Ao parar de hospedar, o host envia `UNREGISTER` e a sessão é liberada na hora.

O código do jogo e da sincronização não muda: o relay só transporta os datagramas.
- **Protocolo:** está descrito no topo de [`src/server/ivcoop_relay.py`](../src/server/ivcoop_relay.py).
- **Lado do jogo:** fica em [`src/net/transport.cpp`](../src/net/transport.cpp) (`StartRelayHosting`, `HandleRelayDatagramLocked` e o `relay_join_token` do `Connect`).

## Configuração no cliente
- **Build publicada:** o endpoint vem embutido no build com `cmake --preset win32-release "-DIVCOOP_DEFAULT_RELAY=<IP_PUBLICO>:7788"`. Sem esse parâmetro, o build hospeda direto. O valor fica no cache do CMake em `build/`.
- **Sobrescrever:** use a variável de ambiente `IVCOOP_RELAY=host:porta`. `IVCOOP_RELAY=off` desliga o relay.
- **Menu F9:** mostra o estado do relay (conectando / via relay / indisponível). O `ivcoop.log` registra cada etapa, dos dois lados.

## Servidor (Proxmox CT103 `ivcoop-updates`, <IP_CT103>)
- **Arquivos:** `/opt/ivcoop-relay/ivcoop_relay.py` (só biblioteca padrão do Python 3) e o serviço systemd [`deploy/proxmox/ivcoop-relay.service`](../deploy/proxmox/ivcoop-relay.service).
- **Roteador do host:** uma regra **UDP 7788 → <IP_CT103>**. Esse modelo não aceita faixas de portas, e foi por isso que o relay passou a usar uma porta só.
- **Atualizar o relay:** copie o arquivo para o host Proxmox, rode `pct push 103 ivcoop_relay.py /opt/ivcoop-relay/ivcoop_relay.py` e depois `pct exec 103 -- systemctl restart ivcoop-relay`.
- **Logs:** `pct exec 103 -- journalctl -u ivcoop-relay -f`.
- **Testes:**
  - `python -m pytest tests/test_relay.py` inclui um teste ponta a ponta com o `CoopRuntime` real (host e 2 amigos).
  - Contra o servidor: `IVCOOP_TEST_RELAY=<IP_PUBLICO>:7788 build/win32-release/Release/ivcoop_tests.exe --relay-only`.

## Limites atuais
- **Latência:** todo o tráfego passa pelo servidor, o que adiciona alguns ms. O host envia 8 bytes extras por pacote. Hole punching direto, usando o relay só como fallback, fica para uma próxima etapa.
- **Sem autenticação no registro:** qualquer um pode registrar uma sessão. Os limites atuais são 4 sessões por IP, 256 no total e 16 clientes por sessão.
- **Encerramento:** se o host cair sem avisar, a sessão expira em 30 s sem keepalive; um cliente parado expira em 60 s.
- **Código legado:** o antigo `src/server/relay_main.cpp` (broadcast ENet, sem salas) não é usado pelo jogo.
