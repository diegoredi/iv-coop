# Contribuindo com o IV-COOP

Obrigado pelo interesse! Contribuições são bem-vindas: correções, funcionalidades, testes no jogo, traduções e documentação.
*English speakers: issues and pull requests in English are welcome too.*

## Antes de começar
- Leia [`AGENTS.md`](AGENTS.md) (regras de engenharia do projeto) e [`HANDOFF.md`](HANDOFF.md) (estado atual, testes pendentes e próximos passos).
- Para mudanças grandes, abra uma issue primeiro para combinar a abordagem.
- Relatos de teste no jogo são muito úteis: diga a revisão (F9), o episódio e anexe o `ivcoop.log` **dos dois PCs** (host e convidado).

## Ambiente
- Windows, Visual Studio 2022 (MSVC, C++20), CMake 3.25+, Python 3.11+.
- GTA IV: The Complete Edition **1.2.0.59** para testar no jogo.

```powershell
cmake --preset win32-release
cmake --build --preset win32-release
ctest --preset win32-release
python tools/fsd_check.py
python -m pytest tests -q
```

## Regras principais (resumo do `AGENTS.md`)
1. Tudo compila para **Win32 (x86)**; o GTA IV é 32-bit.
2. Endereços e assinaturas de memória só em `src/game/signatures/`, por pattern scanning. IDs de nativas vêm do catálogo SC-CL (`natives32.h`) e ficam em `native_ids.hpp`.
3. Nativas RAGE só na thread do jogo; rede e áudio falam com ela por filas.
4. Respeite o Feature-Sliced Design: `common` ← `net`/`game` ← `features` ← `ui` ← `client`/`server` (`tools/fsd_check.py` precisa passar).
5. Verifique o episódio (`EpisodeGuard`) antes de carregar modelos, armas, veículos ou animações.
6. Eventos recebidos da rede nunca são reenviados (sem loops).
7. Nenhum texto de interface fixo no código: use `data/locales/pt-BR.json` e `en-US.json`.
8. Nunca commite binários de terceiros, chaves, senhas, tokens ou endereços de servidores.

## Pull requests
- Um assunto por PR, com descrição do que mudou e de como foi testado (build, testes, jogo).
- Build e todos os testes passando.
- Atualize o `HANDOFF.md` quando mudar o estado do projeto.

Ao contribuir, você concorda que seu código seja distribuído sob a [licença MIT](LICENSE).
