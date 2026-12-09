# FH3 com Playmuth 1.56 em 4K sem MSAA (09/12/2026, PID 165)

**Configuração:** render height 2160, 60 fps, anti-aliasing desligado.

**Resultado:** a mesma parada da execução com MSAA 4x (`console-reports/2026-12-09-fh3-1.56-memoria`). O `vkAllocateMemory` devolveu -2, e o motor mostrou "The PC ran out of memory" (`D3D12 resource 1048384x1x1 HRESULT=0x8007000e`). Aconteceu aos 1692 s de host, cerca de 18 min de jogo: o jogo ficou no menu até perto dos 600 s, contra cerca de 10 min na outra execução. No fim, havia 11997 de 12288 MiB em uso, e o maior trecho livre tinha 15 MiB.

## Comparação

| | 4K MSAA 4x (PID 164) | 4K sem MSAA (PID 165) |
|---|---|---|
| uso logo depois de carregar | 9181 MiB (heap 4425 + resto 4756) | 9273 MiB (heap 4142 + resto 5131) |
| GPU + VirtualAlloc ("resto") no fim | 6241 MiB | 5726 a 5753 MiB, **parado depois de 1100 s** |
| heap do host no fim | 5608 MiB | 6244 MiB, **subindo sempre** |
| tempo de jogo até esgotar | cerca de 10 min | cerca de 18 min |

- O MSAA quase não muda o uso inicial.
- Na execução sem MSAA, a parte GPU + VirtualAlloc estabilizou. Só o heap do host continuou crescendo.

## O sinal

O heap do host pega **uma arena nova de 64 MiB a cada 53 s**, como um metrônomo: 1105, 1158, 1211, 1264 … 1635 e 1690 s. Isso dá cerca de 1,2 MiB/s, até esgotar. A execução com MSAA 4x, a 30 fps, mostra a mesma cadência a partir de 401 s (+53 e +50 s).

O ritmo não depende de:
- **taxa de quadros** (30 contra 60 fps);
- **resolução nem MSAA**;
- **criação de threads**: em cada intervalo de 106 s foram de 48 a 180 threads do pool, sempre com +128 MiB.

Ou algo aloca no heap em ritmo fixo de tempo e nunca libera, ou as liberações vão para classes que não voltam a ser usadas. Como cada shard tem a sua arena atual, o ritmo regular sugere uma única origem.

## Para confirmar (título 1.57)

- A linha "Memoria por origem" mostra os bytes vivos contra os livres nas listas e as classes com mais bytes vivos e livres.
- Cada arena nova passa a registrar quem a pediu: a thread, a classe, o shard e os chamadores no motor ou no jogo.
- Com dois ou três desses registros dá para saber se é vazamento, e de onde, ou fragmentação.
