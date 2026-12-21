# Atualização automática antes de jogar

## Publicar no Proxmox

Use uma VM ou um container Debian dedicado para os downloads. Os modelos do Caddy em `deploy/proxmox/` publicam somente o `latest.json` e os binários do IV-COOP sob `/ivcoop/beta/`. Escolha o endereço HTTPS para os jogadores fora da LAN.

- **Domínio próprio.** Use `Caddyfile` e `ivcoop-feed.caddy` na mesma pasta. Defina `IVCOOP_UPDATE_HOST` no serviço Caddy com o domínio público, como `updates.exemplo.com`. Aponte o DNS para o IP público e encaminhe TCP `80` e `443` ao serviço Caddy da VM. A URL do feed será `https://updates.exemplo.com/ivcoop/beta/latest.json`. [HTTPS automático do Caddy](https://caddyserver.com/docs/automatic-https)
- **IP público provisório.** Use `Caddyfile.ip` como `Caddyfile` e defina `IVCOOP_UPDATE_HOST` com o IPv4 público. Encaminhe TCP `80` e `443` ao Caddy. A configuração solicita um certificado público de curta duração e renova automaticamente. Se o IP mudar, atualize o serviço e a URL de feed nos clientes. [Certificados IP da Let's Encrypt](https://letsencrypt.org/2026/01/15/6day-and-ip-general-availability)
- **IP público com portas alternativas.** Use `Caddyfile.alternative-ports` como `Caddyfile`, mantendo `ivcoop-feed.caddy` e `Caddyfile.funnel` na mesma pasta. Defina `IVCOOP_UPDATE_HOST` com o IPv4 público. Encaminhe TCP externa `18080` à porta interna `80` e TCP externa `18443` à porta interna `443`. O Caddy redireciona o HTTP para `https://IP_PUBLICO:18443/ivcoop/beta/latest.json`. Distribua apenas o certificado público da autoridade do Caddy (`/var/lib/ivcoop-caddy/caddy/pki/authorities/local/root.crt` com a unidade deste projeto) por um canal conhecido. Aponte `ca_cert` para esse arquivo no `update.local.json` de cada PC. A confiança é limitada às conexões HTTPS do launcher. [Certificados internos do Caddy](https://caddyserver.com/docs/caddyfile/directives/tls#internal)
- **Sem domínio ou redirecionamento de portas.** Use uma VM dedicada com Tailscale e instale `Caddyfile.funnel` como `Caddyfile`, ao lado de `ivcoop-feed.caddy`. O Caddy escuta só em `127.0.0.1:8080`. Depois de autenticar a VM e habilitar Funnel na sua conta, use `sudo tailscale funnel --bg 8080` e confira a URL com `tailscale funnel status`. Acrescente `/ivcoop/beta/latest.json` ao endereço HTTPS exibido. Os jogadores acessam pela internet sem instalar Tailscale. [Tailscale Funnel](https://tailscale.com/docs/features/tailscale-funnel)

O painel do Proxmox e o SSH ficam nas interfaces de administração. Apenas o serviço de downloads precisa ficar público.

Na máquina de publicação, instale as dependências e gere o par de chaves uma vez. Guarde a chave privada fora da pasta do projeto e do servidor web. Entregue aos jogadores a chave pública e o endereço do feed por um canal que eles já conheçam.

```powershell
python -m pip install -r src/installer/requirements-launcher.txt
python tools/publish_update.py generate-key --private-key C:\Chaves\ivcoop-private.pem --public-key .cache\release-public.pem
cmake --build --preset win32-release
python tools/publish_update.py prepare --private-key C:\Chaves\ivcoop-private.pem --version 0.1.0-phase1-dev --revision 1 --out-dir dist\update-beta
```

Por padrão, o Caddy lê `/srv/ivcoop-updates/beta/`. Envie primeiro o `ivcoop-<revisão>-<sha256>.asi` para esse diretório. Depois publique o `latest.json`, substituindo-o por uma renomeação no mesmo diretório para que os clientes recebam o arquivo inteiro. Aumente `--revision` a cada novo build publicado nesse canal. O texto passado em `--version` aparece no launcher.

## Configurar cada PC

### Launcher separado para Windows

Extraia todos os arquivos do ZIP do launcher e execute `IV-COOP.exe`. Ele detecta o GTA IV, verifica a atualização, aplica o `.asi` quando necessário e pede à Steam que abra o jogo pelo caminho oficial. Mantenha a pasta `_internal`, a configuração e os certificados junto do executável. O pacote já inclui o runtime Python e as dependências do launcher. Deixe o campo **Opções de inicialização** do GTA IV na Steam sem a configuração temporária do IV-COOP antes de usar esse atalho.

Antes de atualizar o mod, o launcher instala as dependências ausentes de fontes oficiais com versões fixadas e verificação SHA-256. Ele aproveita o Ultimate ASI Loader x86 do FusionFix, preserva os arquivos existentes e solicita autorização do Windows para instalar o Visual C++ x86 quando necessário. O launcher valida novamente as dependências e só então libera a abertura do GTA IV. Se uma dependência continuar inválida, houver conflito ou o Visual C++ pedir reinicialização, o launcher mostra o motivo e interrompe a abertura. [FusionFix](https://github.com/ThirteenAG/GTAIV.EFLC.FusionFix/releases) · [Ultimate ASI Loader](https://github.com/ThirteenAG/Ultimate-ASI-Loader/releases) · [Visual C++ Redistributable](https://learn.microsoft.com/en-us/cpp/windows/latest-supported-vc-redist/)

Para gerar esse ZIP a partir da configuração já preparada para os jogadores:

```powershell
python -m pip install -r src/installer/requirements-launcher.txt pyinstaller
python tools/build_launcher.py --client-dir dist/proxmox/client --output dist/proxmox/ivcoop-launcher.zip
```

### Launcher em Python

1. Extraia o pacote do IV-COOP em uma pasta permanente e instale Python e as dependências com `python -m pip install -r src/installer/requirements-launcher.txt`.
2. Em `src/installer/`, copie `update.example.json` para `update.local.json`. Troque `feed_url` pela URL HTTPS real do `latest.json` e coloque `release-public.pem` na mesma pasta. Use `game_dir` no JSON se precisar selecionar uma instalação específica. Em um servidor de teste com CA privada, `ca_cert` aceita o certificado da autoridade somente para as requisições do launcher. Caminhos relativos são resolvidos a partir do arquivo de configuração.
3. Abra `src/installer/play_ivcoop.bat` ou use **Jogar IV-COOP** no instalador gráfico. Se o Windows pedir elevação para trocar o plugin, aprove a atualização. O jogo é iniciado pelo launcher normal, sem receber a elevação do atualizador.

Para apenas conferir a atualização com o jogo fechado, execute `python src/installer/ivcoop_launcher.py --update-only`.

O servidor precisa estar acessível quando o launcher iniciar. Se uma atualização válida ainda estiver sendo publicada, mantenha o `latest.json` anterior disponível até o envio do novo binário terminar. A versão local anterior fica em `ivcoop_backup/previous_ivcoop.asi` após uma troca.

## Launcher 2.0, GitHub Releases e o canal antigo (desde a rev. 42)

Há dois canais assinados com a mesma chave:

- **v2 (principal):** GitHub Releases (`https://github.com/diegoredi/iv-coop/releases/latest/download/latest.json`), com uma cópia idêntica em `/srv/ivcoop-updates/beta/v2/` no servidor próprio como reserva. O manifesto tem `"channel": "v2"` e o campo `launcher` (pacote zip, revisão, SHA-256). O `.asi` deste canal é compilado **sem** relay padrão (`-DIVCOOP_DEFAULT_RELAY=`), para não publicar nenhum endereço.
- **Antigo (launcher 1.x):** `/srv/ivcoop-updates/beta/latest.json`, sem `channel`, com o `.asi` compilado **com** o relay embutido. O launcher 1.x não sabe se atualizar; esse `.asi` mostra no jogo um aviso para baixar o launcher 2.0.

O launcher 2.0 lê `update.local.json`:

```json
{
  "feeds": [
    {"url": "https://github.com/diegoredi/iv-coop/releases/latest/download/latest.json"},
    {"url": "https://<servidor>/ivcoop/beta/v2/latest.json", "ca_cert": "ivcoop-ca.crt"}
  ],
  "public_key": "release-public.pem",
  "relay": "<servidor>:7788"
}
```

- Tenta os feeds em ordem (rede, TLS ou cópia inválida passam para o próximo).
- Antes de abrir o jogo grava `plugins/ivcoop-launcher.txt` (`launcher=<revisão>`, `relay=<host:porta>`), que o `.asi` lê. Ordem do relay no `.asi`: `IVCOOP_RELAY`, depois o launcher, depois o valor embutido na build.
- Se o manifesto oferece um launcher de revisão maior que `LAUNCHER_REVISION` (`src/installer/ivcoop_launcher.py`), baixa o zip, confere o SHA-256, extrai em `.update-staging/` e o executável novo (`--finish-update`) substitui os arquivos depois que o antigo fecha. `update.local.json`, `ivcoop-ca.crt` e `release-public.pem` locais nunca são trocados.
- A troca de canal aceita a mesma revisão com conteúdo diferente; revisão menor continua recusada.

Pacotes do launcher: o **público** (GitHub) leva um `update.local.json` só com o feed do GitHub e sem relay; o **privado** (distribuído pelo dono do servidor) leva os dois feeds, o certificado da CA e o relay. Os programas são os mesmos.

### Gerar o pacote do launcher (antivírus)

O launcher 2.0 publicado na rev. 42 é acusado pelo Windows Defender como `Trojan:Win32/Wacatac.B!ml` (falso positivo de heurística de aprendizado de máquina; conferido em 2026-12-21: código de máquina idêntico ao bootloader oficial do PyInstaller 6.22.3 e todo o Python igual ao código-fonte). Para reduzir isso:

- Gere o pacote com um PyInstaller cujo **bootloader foi compilado localmente** (MSVC x64), num venv separado:
  ```
  python -m venv .cache/pyi-venv
  .cache/pyi-venv/Scripts/python -m pip download pyinstaller==6.22.3 --no-binary :all: --no-deps -d .cache/pyi-src
  (extraia o .tar.gz; em pyinstaller-6.22.3/bootloader) ../../../pyi-venv/Scripts/python ./waf distclean all --target-arch=64bit --msvc_targets=x64
  .cache/pyi-venv/Scripts/python -m pip install ./.cache/pyi-src/pyinstaller-6.22.3 cryptography==50.0.2 pefile==2024.8.26
  .cache/pyi-venv/Scripts/python tools/build_launcher.py --client-dir <config> --output <zip>
  ```
- `build_launcher.py` grava o recurso de versão do Windows (produto, descrição, versão) e desliga o UPX.
- Antes de publicar, escaneie o executável extraído: `MpCmdRun.exe -Scan -ScanType 3 -File <pasta> -DisableRemediation`.
- A solução definitiva é assinar o executável (Authenticode); sem assinatura, outro antivírus ainda pode acusar.

### Publicar uma revisão nos dois canais

1. Compile duas vezes com a mesma versão/revisão: com `"-DIVCOOP_DEFAULT_RELAY=<servidor>:7788"` (canal antigo) e com `"-DIVCOOP_DEFAULT_RELAY="` (v2). Guarde cada `ivcoop.asi`.
2. Canal antigo: `python tools/publish_update.py prepare ... --asi <asi com relay> --out-dir dist/proxmox/beta-revision-N` (copie antes o `latest.json` anterior) e envie para `beta/`.
3. v2: `python tools/publish_update.py prepare ... --asi <asi sem relay> --channel v2 --out-dir dist/github/release-N` e, quando houver launcher novo, `--launcher-zip <zip público> --launcher-revision <R> --launcher-version <V>` (aumente `LAUNCHER_REVISION` no código antes de gerar o zip). Envie os arquivos para `beta/v2/` e crie a release: `gh release create v<versão>-revN dist/github/release-N/* --latest`.
4. Confira os dois feeds com `fetch_release` do `ivcoop_update.py` e o SHA-256 dos arquivos.
