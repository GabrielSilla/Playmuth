# Azimuth 1.0.4 — auditoria para Playmuth 1.54

Executável extraído da cópia local `azimuth-windows.zip`, sem alteração. O recurso de versão PE informa FileVersion e ProductVersion 1.0.4.

- SHA-256: `56d2c9cb6ccf3ae1836dee9676b64285f3a247efa2d12cf02c6c742696b3b092`.
- Arquivo: 8.613.376 bytes; imagem: 9.052.160 bytes; base `0x140000000`.
- Entrada: RVA `0x5f6afc`; load config: RVA `0x726290`, tamanho `0x140`.
- CFG obrigatório ausente; flags e campos do load config compatíveis com as verificações existentes do loader.
- 291 imports no executável. Novos imports ausentes no host: `USER32!IsIconic` e `KERNEL32!GetFileTime`, implementados na 1.54. `RtlCaptureContext`, `RaiseException` e `RtlUnwindEx` já são entradas especiais de assembly em `guest_abi.c`.

`GetFileTime` consulta o descritor pelo cache, usa `fstat` e converte os tempos reais para FILETIME. Aceita saídas nulas, recusa handles inválidos e preserva os erros de abertura/consulta. A data de criação no Linux segue a mesma convenção já usada pelo host (ctime); no PS5 usa birthtime. `IsIconic` consulta o bit WS_MINIMIZE do estilo da janela, sem alterar o estado.

Há 39 ocorrências dos bytes `DXBC`; 38 são contêineres completos com limites de chunks válidos, listados em `embedded-shaders.json`. Não há strings `D3DCompile`, `d3dcompiler`, `cs_5_0`, `vs_5_0` ou `ps_5_0` no executável. Isso indica que o motor passou a incorporar os shaders fixos pré-compilados; não prova cobertura de todos os caminhos em execução. A tabela de shaders dos motores anteriores foi preservada. O script de pré-compilação reconhece o hash completo do 1.0.4 e permite adicionar dumps explícitos.

O pacote não contém o motor nem seus arquivos de dados. Configurar o 1.0.4 no PC e copiar a pasta completa, incluindo o `data` desta versão. Não combinar o executável novo com o `data/bin` do 1.0.2.

Verificações de build e testes locais não substituem o teste do launcher e do jogo no PS5. Validação no console pendente.

## Validação local

- Host Linux: reconheceu o perfil 1.0.4, validou hash/layout/load config, mapeou em `0x140000000` e resolveu **291/291 imports**. Parada planejada `host-stop=mapa`, sem executar o entry point do motor. Log em `title/build/engine-1.0.4-map/stdout.txt`.
- Testes de arquivos passaram, incluindo tempos reais após reabertura pelo cache de descritores, saídas opcionais e erro de handle inválido em GetFileTime.
- **40 verificações de janelas/GDI passaram**, incluindo IsIconic com estilo normal, minimizado, restaurado e handle nulo.
- Testes Linux compilados com GCC 15, `-O0` e exceções de `-Werror` apenas para os avisos preexistentes `unused-result`, `misleading-indentation` e `unused-function`. Nenhuma dessas exceções foi incorporada aos scripts do projeto ou ao build PS5.
- Build PS5 com Clang 21.1.8 e SDK v0.45, mantendo `-Werror`: runtime, ausência de syscalls diretas, imports de memória/GS e estrutura ELF/SELF aprovados.
- SHA-256 do eboot 1.54: `97b4bfbf646090fb6a8725e389cbd2cd6f0b4183d5b9c92ef771e6d2aa2e3671`.

Próximo teste: configurar o Azimuth 1.0.4 no PC e transferir a pasta completa ao PS5; verificar launcher, início do jogo, áudio, controle e uma sessão longa. Não há confirmação de gameplay do 1.0.4 neste relatório.
