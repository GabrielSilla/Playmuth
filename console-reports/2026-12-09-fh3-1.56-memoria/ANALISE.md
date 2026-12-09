# FH3 com Playmuth 1.56: "The PC ran out of memory" (09/12/2026, PID 164)

## O que aconteceu

O jogo rodou e foi jogável por cerca de 9,8 min. Depois disso, o motor parou:

```
STOPPED D3D12 resource dimension=1 1048384x1x1 mips=1 format=0 flags=0x0 HRESULT=0x8007000e at game+0x1a80b56
```

O `vkAllocateMemory` devolveu -2 (`VK_ERROR_OUT_OF_DEVICE_MEMORY`) ao criar um buffer de 1 MiB. A memória direta do título é de 12288 MiB. Na parada, havia 11849 MiB em uso, e o maior trecho livre tinha 16 MiB. O klog não mostra crash; é falta de memória de verdade.

Configuração do motor: render height 2160, anti-aliasing 4x (o do console), 30 fps.

## Evolução (linhas "Memoria flexivel" do host.txt)

| tempo | blocos do alocador do host | outra memória direta (GPU + VirtualAlloc) | direta em uso |
|---|---|---|---|
| 0 s | 128 MiB | 2 MiB | 130 MiB |
| 57 s | 4225 MiB | 4729 MiB | 8954 MiB |
| 98 s | 4489 MiB | 4756 MiB | 9245 MiB |
| 318 s | 5160 MiB | 5747 MiB | 10907 MiB |
| 596 s | 5608 MiB | 6241 MiB | 11849 MiB |

- **Carregamento.** Cerca de 9 GB já estão em uso aos 98 s, divididos meio a meio entre o heap do host e o restante (GPU e commits de `VirtualAlloc`).
- **Jogo.** Depois disso o uso cresce em degraus, cerca de 2,6 GB em 8 min, até esgotar. O maior degrau é +1,37 GB entre 149 e 237 s.
- **Threads.** O motor criou 2187 threads, 1797 delas threads do pool do host (`0x1004368c0`, uma por espera ou timer). O crescimento por intervalo **não** acompanha a criação de threads: por exemplo, 244 threads entre 237 e 289 s com +35 MiB. Um vazamento por thread é improvável.

## Hipóteses (não comprovadas)

1. **Alocador do host.**
   - Os blocos pequenos (< 1 MiB) vêm de arenas de 64 MiB separadas em 68 classes e 16 shards, sem coalescência.
   - As arenas nunca voltam ao sistema.
   - A memória que o jogo libera numa classe não serve para outra.
   - O arredondamento das classes perde até 25%.
   - Os 78 chunks (4,9 GB) podem estar bem acima do que o jogo realmente mantém vivo. O log atual não mostra quanto está livre nas listas.
2. **GPU em 4K com MSAA 4x.**
   - O FH3 do Xbox One renderizava em 1080p sem MSAA.
   - Alvos de 3840x2160 com 4 amostras ocupam centenas de MiB cada um.
   - O log atual não separa GPU de `VirtualAlloc`.
3. **Commits de `VirtualAlloc` do jogo.** O XMemAlloc do kernelx emulado pode não devolver memória direta no decommit. Só os primeiros 306 commits estão no log (684 MiB).

## Próximos passos

- Instrumentar um relatório periódico com:
  - os bytes vivos versus livres nas arenas (listas e quarentena);
  - os blocos grandes vivos;
  - a memória direta comprometida por `VirtualAlloc`;
  - a soma de `vkAllocateMemory` menos `vkFreeMemory`, que o host já intercepta em `gpu/Vulkan.cpp`.
- Teste rápido sem código: no FH3, render height 1440 ou 1080 e anti-aliasing desligado, para medir o peso da GPU.
