# Validation du workflow Cauldron

## Protocole exercé

Validation sur la RX 9070 avec le pilote 26.20.25.01 LLPC, à 3840 × 2160 native. Le lot complet a démarré par la compilation incrémentale, puis testé le direct, le profil combiné et le Denoiser AMD à un rayon. La référence du lot garde les autres directionnelles à 40 rayons. Les DLL de référence ont été réutilisées.

| Étape | Cas exécutés | Vérification |
|---|---:|---|
| Rapide, 60 trames | 3 | Combiné 0,03185 %. AMD à un rayon écarté à 1,86151 %. |
| Intermédiaire, 240 trames | 4 | Combiné 0,06361 % au quartier dense et 0,06062 % sur la scène rapide. |
| Longue, 600 trames | 2 | Combiné 0,06278 % et gain GPU de 2,76 ms. |
| Finale, 600 trames inversées | 2 | Combiné confirmé à +0,72 ms GPU. Le FPS moyen passe de 52,40 à 46,28 dans cette série. |

Un premier pilote appliquait un seuil GPU de 0,15 ms à l’intermédiaire. Il a écarté le profil combiné sur un écart GPU de −0,05 ms dans le quartier dense, alors que le même lot mesurait +4,27 ms sur la scène rapide avec deux captures conformes. Le protocole livré présélectionne sur l’image et réserve le seuil GPU aux deux ordres longs.

Un lot Classifier séparé a terminé à 0,03019 % et 15,21 → 12,63 ms GPU sur 60 trames. Les valeurs sont des mesures de validation du banc. Le fichier de [reprise](session-reprise.md) conserve les conclusions des campagnes graphiques précédentes.

Le lot MDLAS et hybride a rendu deux paires alignées à 240 trames, chacune à 0,06361 %. Le GPU médian passe de 17,04 à 13,73 ms en MDLAS et de 16,57 à 20,96 ms en hybride sur cet essai. La qualification intermédiaire est visuelle. La confirmation finale du lot principal concerne BLAS/TLAS.

## Reprise mesurée

| Exécution | Lancements GPU | Cas réutilisés | Temps mur | Sortie de synthèse |
|---|---:|---:|---:|---:|
| Première exécution | 11 | 0 | 143,13 s | 5 lignes, 369 octets UTF-8 |
| Même commande, même destination | 0 | 11 | 5,33 s | 5 lignes, 369 octets UTF-8 |

Les deux mesures comprennent l’appel incrémental à MSBuild et le calcul du rapport. Les octets correspondent aux lignes capturées jointes par le séparateur Windows. Le lot complet conserve 100 fichiers, soit 9 374 368 octets, dans son répertoire de résultats. Les appels GPU évités et le temps de reprise sont mesurés. La consommation de tokens et un comparatif historique des appels aux outils restent non mesurés.

## Vérification des outils

- Codex CLI 0.153.4 a découvert les deux Skills comme actifs via `skills/list` depuis la racine du dépôt. Les liens de leurs références ont été vérifiés localement. Les deux parcours ont servi à trouver les commandes de compilation, de qualification et de reprise, sans instancier un agent supplémentaire.
- `tests/Test-CauldronStudy.ps1` vérifie le verrou contre un second écrivain, la restauration après une interruption simulée, la relance d’un processus simulé en échec, la conservation de la tentative, la réutilisation puis l’invalidation d’un résultat altéré ou à signature différente.
- Le lot conserve les exports par trame, les captures, la configuration, les empreintes des DLL et les logs. Les rapports d’étape et les données de validation figurent dans `work/rt-workflow-validation` depuis la racine du workspace.
