# Save-BKP 0.6.5 — payload experimental para PS5

Um único ELF com backup automático ao fechar apps, painel web e restauração
explícita. Não depende de Garlic SaveMgr nem de outro payload de saves.
Compilado com ps5-payload-sdk v0.45; alvo informado: firmware 13.00 e WebKit Auto Loader.

**Estado de validação:** a versão 0.2 executou no console do usuário e o painel
confirmou um backup nativo de PPSA27836: 5 arquivos, 17.051.924 bytes. As funções
novas da 0.6 passaram nos testes locais e a interface foi conferida no navegador
com dados de teste. **Montagem nativa, carregamento do save restaurado pelo jogo
no PS5 e recuperação após formatação ainda não foram validados. Não formate o
console para fazer o primeiro teste.**

## Carregar e abrir

1. Conecte um USB exFAT gravável. Use somente um USB para backups.
2. Faça o jailbreak e envie `dist/save-bkp-0.6.5.elf` ou `dist/save-bkp.elf` ao ELF
   loader do seu ambiente (a porta é a configurada nele, frequentemente 9021).
3. Abra `http://<IP-do-PS5>:9088` no PC ou celular da mesma rede.
4. Salve normalmente no jogo, feche o aplicativo e aguarde no menu a notificação.

É payload, não PKG nem aplicativo com ícone na TV. A partir da 0.6, carregar outro ELF compatível solicita a troca automática da instância. Veja a seção abaixo. Versões 0.5 e anteriores ainda precisam ser encerradas manualmente uma vez.
Um reinício exige carregar o payload novamente. Repouso não foi validado.

## Troca automática de instância (0.6 ou posterior)

Carregar um ELF novo solicita o encerramento cooperativo do dono do bloqueio.
A instância antiga conclui a cópia ou restauração já iniciada, deixa de aceitar
novas restaurações, fecha o servidor e o monitor, transfere os títulos/eventos
pendentes para `reload.state` e libera o bloqueio. A nova só inicia depois disso.
O painel fica brevemente indisponível durante a troca; recarregue o navegador.
Não usa sinais de encerramento nem mata processos pelo PID. Requisições antigas
têm um identificador da instância e não encerram a sucessora por engano.

**Primeiro upgrade:** versões 0.5 ou anteriores não implementam esse protocolo.
A 0.6 reconhece esse caso e recusa encerrar a antiga à força. Pare a antiga pelo
gerenciador ou reinicie o PS5 uma vez; a partir da 0.6, as próximas trocas serão
automáticas. Não apague `daemon.lock` enquanto uma instância estiver ativa.

A nova aguarda até cinco minutos. Se a operação antiga demorar mais, a nova
encerra sem assumir o controle; a antiga ainda pode terminar o pedido de saída
quando concluir o trabalho. Aguarde e reenvie o ELF. Um bloqueio adicional impede
que duas instâncias tentem fazer a atualização ao mesmo tempo. A fila é transferida
se o arquivo de estado puder ser gravado; em caso de falha, aparece uma notificação.
Os testes locais exercitam a exclusividade entre processos, espera, identificador
incorreto, limite de espera e recusa de versões legadas. Troca no PS5 ainda precisa
de validação prática.

## Correção de inicialização 0.6.1

Após o erro genérico “Falha ao obter controle exclusivo”, a consulta pelo Prospero
confirmou que não havia Save-BKP em execução, a porta 9088 estava fechada e os
arquivos daemon.lock/reload.guard estavam vazios. A versão 0.6 não tinha registro
suficiente para determinar a syscall que falhou.

A 0.6.1 usa arc4random_buf do SDK, em vez de exigir acesso direto a /dev/urandom,
para os identificadores de instância e tokens do painel. Registra a etapa e errno
em /data/save-bkp/startup.log; a notificação de falha também inclui esses dados.
A causa exata do erro observado ainda depende desse diagnóstico no console.
Dezessete testes locais e a suíte HTTP passaram; validação desta correção no PS5
continua pendente.

## Proteção da fila durante restauração (0.6.2)

As versões até 0.6.1 impediam a execução enquanto pausadas, mas acumulavam eventos.
Ao retomar, um evento da criação do save de base poderia substituir o backup real.

A 0.6.2 limpa a fila ao pausar e ao retomar, descarta aberturas/fechamentos durante
a pausa e estabelece uma nova observação de base antes de aceitar sessões novas.
Um jogo já aberto ao retomar não gera backup apenas por fechar. A fila antiga
importada por troca de instância também é descartada quando a pausa está ativa.
A fila é conferida novamente antes de iniciar uma cópia que estava aguardando o
bloqueio de operações. Mantém a pausa persistida até você retomar explicitamente.

O teste de regressão cobre fila anterior, abertura/fechamento pausado, retomada
com jogo aberto e uma nova sessão legítima depois da retomada. A correção passou
nos testes locais; validação no PS5 ainda está pendente.

## Diagnóstico de restauração e pilha (0.6.3)

Na tentativa com os três slots locais já criados, o processo 0.6.1 deixou de
responder. A área de recuperação continha o plano de três itens e item-000 vazio,
sem incoming.img nem imagens montadas. O código usava dois buffers de 64 KiB na
pilha da função de cópia, chamada pela thread HTTP com pilha padrão. Esse uso
excessivo de pilha é uma causa provável, ainda sem confirmação de crash dump.

A 0.6.3 aloca os buffers no heap e cria a thread HTTP com pilha explícita de 2 MiB.
O teste de regressão copia um arquivo binário com a pilha do processo limitada a
64 KiB. restore.log registra com sincronização as etapas de planejamento, cópia,
credenciais, chaves, montagem e publicação, além do resultado e erro. O arquivo
fica em /data/save-bkp/restore.log. Montagem e restauração no PS5 ainda precisam
ser confirmadas na prática.

Durante a investigação foi preservada no PC uma cópia dos 11 arquivos do backup
PPSA31544-1793990907-100, totalizando 50.793.200 bytes, com tamanhos conferidos e
hashes SHA-256 locais. Está em recovery-on-pc/ e é ignorada pelo Git. Essa cópia
não modifica o USB e não transforma a restauração nativa em operação validada.

## Privilégios temporários de montagem (0.6.4)

A tentativa no console com 0.6.3 avançou pelas cópias temporárias e preservação do
save local. Depois foi recusada pela checagem getuid()!=0. Essa versão pressupunha
que o loader já havia entregue UID 0 ao processo.

A 0.6.4 captura UID efetivo, real, salvo, authid e capabilities do próprio PID pelas
APIs do SDK. Prepara temporariamente os três UIDs como root, authid de montagem e
capability de PFS. Reconfere os valores antes de montar. Ao finalizar ou falhar,
tenta repor e verificar todas as credenciais capturadas. Se a preparação falhar,
registra a etapa e retorno e não publica o contêiner substituto.

Não exige uma configuração adicional no menu do console; depende de o jailbreak
e o SDK fornecerem acesso às credenciais do processo. Não cria um novo exploit.
Os testes simulam credenciais para verificar reversão normal e falha em cada
escrita de preparação; não mudam as credenciais da máquina de testes. Os 17 testes
de cópia/estado, a suíte HTTP e os testes de credenciais passaram. A preparação
real e a montagem no PS5 ainda precisam ser confirmadas na próxima execução.

## Aviso para criar um save local (0.6.5)

Quando falta um contêiner local necessário, a API retorna LOCAL_SAVE_REQUIRED com
o nome do arquivo/slot. O diálogo mostra um aviso destacado: abrir o jogo no
usuário de destino, avançar até salvar no mesmo slot, fechar o jogo e tentar
restaurar novamente. A cópia do USB continua preservada e os backups automáticos
permanecem pausados. O botão Tentar novamente permite repetir sem fechar o diálogo.
O aviso anterior é limpo ao iniciar uma tentativa nova.

O pré-processamento verifica todos os slots antes de substituir qualquer save.
Também identifica ausência da chave .bin local necessária a saves PS4. Os testes
cobrem ausência total e falta de apenas um dos slots, verificando que nenhum save
local é substituído nesses casos. Não há criação automática de contêiner/registro.

## Painel

A área **Backups disponíveis** mostra cartões com nome do jogo, ID, data, tamanho,
quantidade de arquivos e botões **Ver arquivos do backup** e **Restaurar**. Os
detalhes da cópia mais recente aparecem automaticamente. A lateral mostra as
pastas concluídas e tentativas incompletas no USB.

O nome é lido dos `param.json` locais do título; se não estiver disponível, tenta
um campo TITLE de SFO dentro dos metadados copiados para o backup. A primeira
localização titleName encontrada no JSON é usada (não há escolha de idioma nesta
versão). Playmuth e ProsperoEden também têm nomes conhecidos. Quando não encontra
metadados, mantém o ID; não usa uma tabela online para adivinhar nomes.

O inventário `files.tsv` lista caminhos de origem e tamanhos dos arquivos copiados
e comparados byte a byte. É possível filtrar por usuário, ID ou nome no caminho.
Tentativas incompletas só mostram o que já conseguiu copiar. Backups 0.1 não têm
inventário. A interface atualiza a cada 5 segundos, lista até 1.000 tentativas e
exibe até 500 arquivos por filtro. Relatórios individuais têm leitura limitada a
1 MiB; os arquivos completos permanecem no USB.

## Descoberta e conteúdo

Enumera processos a cada 2 segundos e usa `sceKernelGetAppInfo` para reconhecer
PPSA, CUSA e FAKE seguidos por cinco dígitos. Após três consultas sem qualquer
processo do título, agenda a cópia. Abrir o menu PS não encerra um processo.
Não consulta o banco do ShadowMount+: observa os títulos quando executam. Apps
que abrem e fecham entre consultas ou têm IDs diferentes podem não ser detectados.

**Saves PS4/PS5:** preserva as árvores existentes `savedata`, `savedata_meta`,
`savedata_prospero` e `savedata_prospero_meta` de cada usuário em `/user/home`.
Por enquanto cada snapshot nativo contém o conjunto completo desses saves; o
nome/ID no cartão indica o título que disparou a cópia. Os usuários ficam em
origens separadas (`source-0001`, etc.); `manifest.txt` registra o mapeamento.
Não copia jogos, contas, troféus ou todos os bancos do sistema.

**ProsperoEden, PPSA99008:** regras padrão para
`/data/prosperoeden/user/nand/user/save` e `.../nand/system/save`.

**Playmuth, FAKE78002:** tenta `saves` e `data/saves` em `/data/PC/FH2` e
`/data/azimuth-ps5`. Ainda é necessário confirmar o caminho real da instalação do
usuário. Sem qualquer caminho existente, a cópia fica incompleta.

Para outros homebrews ou instalações diferentes, edite `/data/save-bkp/rules.conf`
a partir de `rules.example.conf`. Esse arquivo substitui as regras padrão e é
lido em cada cópia/restauração. Só aceita caminhos absolutos em `/data`, sem
travessia de diretórios, links ou comandos. Os saves dos homebrews mantêm os
perfis internos como estavam no backup; não há conversão de perfil do emulador.

## Uma cópia atual por jogo/app

Cada nova cópia vai primeiro para `save-bkp/<TITLE>-<timestamp>-<pid>.partial`.
Somente depois de copiar, sincronizar e verificar os arquivos ela é promovida a
uma pasta concluída. Só então o payload remove snapshots concluídos anteriores
com o mesmo título e um manifesto válido. Outros títulos e os saves do console
não são removidos. Se a nova cópia falhar, a anterior permanece.

O catálogo apresenta a cópia concluída mais recente de cada título, mesmo antes
de limpar versões legadas. Na próxima cópia bem-sucedida desse título, elimina
as anteriores da versão antiga. A política é por ID do aplicativo; um backup de
ProsperoEden pode conter saves de vários jogos emulados.

Falhas ou interrupções podem deixar `.partial`; essas pastas nunca substituem
uma cópia concluída e ainda podem precisar de limpeza manual. Se a remoção da
versão anterior falhar, registra `RETENTION_FAILED_NEW_BACKUP_PRESERVED` e mantém
a nova cópia, podendo temporariamente haver mais de uma versão concluída.

## Restaurar sem remover o backup do USB

O botão abre um diálogo para escolher a origem e, no caso nativo, o usuário atual
do PS5. A operação só é enviada por POST com token de sessão contra requisições
cruzadas de outros sites. O USB é usado somente para leitura durante a restauração.
Não há restauração automática na inicialização ou ao fechar apps.

### Jogos nativos PS4/PS5 — experimental

O primeiro mecanismo **requer que já exista um save local do mesmo jogo e slot**
no usuário escolhido. Não cria contas, não registra slots novos no banco de saves
e não presume que o ID do usuário antigo continuará igual depois de formatar.

Fluxo previsto após reinstalação (ainda precisa ser validado):

1. Instale o jogo e carregue o payload com o USB antigo conectado.
2. Abra o botão Restaurar para pausar os backups automáticos antes de preparar o
   save local. Uma primeira instalação do payload com backups anteriores no USB
   também começa pausada, quando não há estado local reconhecido.
3. No usuário que receberá o progresso, abra o jogo e crie um save do mesmo slot.
4. Feche todos os jogos e aplicativos.
5. No painel, escolha o usuário antigo do backup e o usuário atual de destino.
6. Clique em Restaurar agora. Não inicie apps enquanto prepara a restauração.
7. Abra o jogo e confira se o progresso carregou. Só depois clique em
   Retomar backups automáticos.

O payload copia as imagens criptografadas para uma área temporária no SSD,
desempacota a chave usando o serviço PFS do console e monta cópias de trabalho do
backup e do save local. Verifica TITLE_ID e SAVEDATA_DIRECTORY de ambos. Copia os
arquivos de progresso para a base local, **preservando o sce_sys do destino**, que
contém a identidade do usuário. Desmonta as imagens e prepara a substituição do
contêiner local, sem alterar o banco que já registra aquele slot. PS4 exige a
chave `.bin` correspondente no backup e no save local. Slots `sce_bu_` não são
restaurados separadamente.

O save local anterior é guardado em `/data/save-bkp/restore-recovery/`, com um
plano que mapeia as origens e destinos. O código muda temporariamente as
credenciais do próprio processo para chamar as APIs de montagem e depois tenta
restaurá-las. Precisa dos privilégios fornecidos pelo loader.

**Limitações:** não é uma importação universal nem uma recuperação pós-formatação
comprovada. Alguns jogos podem vincular dados internos à conta, versão ou outros
metadados. O contêiner local precisa ter capacidade suficiente. Não corrige
contêineres corrompidos, não recria chaves ausentes e não converte PS4 para PS5.
A API de montagem pode falhar no ambiente real. Uma operação com vários slots
pode parar depois de restaurar alguns; o resultado informa a quantidade concluída.
Se houver falha de energia durante uma substituição, não há garantia de transação.

### Homebrews

Copia somente as origens do manifesto que correspondam às regras atuais daquele
app. Prepara e verifica uma nova árvore, move os dados locais anteriores para a
área de recuperação e publica a nova cópia. Não exige um save nativo de base e
não modifica o USB. Caminhos não autorizados nas regras são recusados. É
necessário instalar o app/configurar os caminhos na instalação nova.

### Pausa dos backups

Abrir o diálogo de restauração pausa os backups automáticos e invalida uma cópia
em andamento antes de ela poder substituir a antiga. A pausa fica persistida em
`/data/save-bkp/automatic.paused`, inclusive após reiniciar. Restaurar não retoma
os backups automaticamente: aguarda você conferir o progresso e usar o botão
Retomar backups automáticos. Isso evita substituir o backup antigo pelo save
novo criado apenas para servir de base.

## Onde grava

- USB: somente dentro de `save-bkp/`. Valida a montagem exFAT (`exfatfs` ou `exfat`)
  e não usa armazenamento alternativo para os backups automáticos.
- Console: `/data/save-bkp/` para estado, logs, trabalhos de restauração e dados
  de recuperação. As restaurações explícitas também substituem os saves locais
  selecionados. O modo automático só abre os saves de origem para leitura.
- Logs: `events.log` e `discovered-titles.log` dentro de `/data/save-bkp/`.

O painel não tem login; token de requisição não é autenticação de usuário. Quem
acessa a mesma rede pode consultar metadados e operar o painel, inclusive
restauração. Use uma rede local confiável e não exponha a porta 9088 na internet.

## Limites do backup automático

Só copia quando nenhum título monitorado está aberto. Outro app observado durante
a cópia invalida a tentativa. Falha na consulta de processos não gera eventos de
fechamento. Não é snapshot transacional: serviços ainda podem gravar, e apps muito
curtos podem passar entre consultas. Verificar bytes não prova que o jogo aceitará
o save. Um kernel panic durante a partida não dispara backup e pode afetar o USB.
O exFAT não oferece garantia contra interrupção de energia.

A lista de títulos/eventos fica em memória, até 256 títulos por sessão. Eventos
não concluídos são perdidos ao reiniciar. Não há backup periódico nesta versão.
Os diretórios de recuperação no SSD não são apagados automaticamente.

## Compilar e testar

```sh
make -C save-bkp
make -C save-bkp test
sha256sum save-bkp/dist/save-bkp.elf
```

Dezessete testes locais cobrem cópia, gatilho, links e retenção. Os testes HTTP exercitam
o servidor real com fixtures: catálogo, nomes JSON/SFO, metadados corrompidos,
limites de acesso, tokens, pausa, restauração de homebrew, preservação do USB,
cópia de recuperação, pré-condições nativas e preservação de sce_sys no motor de
cópia. O navegador foi usado para verificar os cartões e o diálogo de usuários
com dados de teste. Esses testes não simulam a criptografia/PFS do hardware.

## Referências

- [ShadowMountPlus: AppInfo](https://github.com/drakmor/ShadowMountPlus/blob/main/include/sm_platform.h)
- [SDK: enumeração de processos](https://github.com/john-tornblom/ps5-payload-sdk/tree/master/samples/ps)
- [Backup-SAV-PS5: caminhos nativos](https://github.com/logic-68/Backup-SAV-PS5)
- [ProsperoEden: dados do app](https://github.com/blackbearreloaded/ProsperoEden/blob/main/docs/INSTALL.md)
- [Garlic SaveMgr: referência de APIs de PFS e identidade dos saves](https://github.com/earthonion/garlic-savemgr)

Implementação própria; não incorpora código do Garlic. GPL-3.0-or-later, conforme
a licença do repositório pai.
