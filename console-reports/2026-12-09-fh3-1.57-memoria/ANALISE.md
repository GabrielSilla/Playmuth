# FH3 com Playmuth 1.57 (09/12/2026, PID 166): memória por origem

**Configuração:** 4K, sem MSAA, gráficos *high*, 60 fps. Logs baixados aos ~481 s, com o jogo ainda rodando.

| Origem | MiB aos 481 s |
|---|---|
| Direta em uso | 11900 de 12288 |
| Heap do host | 5244 |
| ├ arenas | 4736 |
| │ ├ vivos | 2142 (pedidos 1805) |
| │ ├ quarentena | 20 |
| │ ├ **livres nas listas** | **2294** (320 KiB: 690, 768 KiB: 375, 160 KiB: 259, 512 KiB: 213) |
| │ └ ainda não usados | 264 |
| └ blocos grandes | 508, em 92 blocos |
| VirtualAlloc | 2471 |
| GPU | 3781, em 175 alocações; parada desde ~370 s, e o que entra e sai a cada 10 s se compensa |
| Não explicado | 403 |

## Conclusões

- **O maior desperdício está no heap do host.** Os 2,3 GB livres nas listas são mais do que o heap tem em uso, e estão em classes de 160 a 768 KiB, que não voltam ao sistema.
- **Os blocos livres ficam presos ao shard.** Só um pedido da mesma classe no mesmo shard (de 16) consegue reaproveitá-los. O jogo criou 2777 threads.
- **A GPU não vaza.** O MSAA e a resolução pesam pouco perto disso.
- **Liberações duplas:** 19.454 no contador, quase todas durante o carregamento.

A correção está no título 1.58: veja `HISTORICO_DE_ALTERACOES.md`.
