# Forge · C++ / OpenGL

[![Czternaście sekund filmu: dziecko puszcza latawiec, narysowane konturem i płaskimi tonami; stary latarnik stoi w deszczu, najpierw w świetle latarni, potem narysowany; obraca się mosiężny instrument](images/showreel.webp)](https://github.com/DXtR1337/forge-renderer/releases/download/v0.2.0/Forge-Keeper-2160p24.mp4)

*The Kite* narysowane, *The Keeper* w świetle, a potem narysowany, *Meridian* w świetle. Całość to [jeden plik JSON](../examples/showreel.json) i sceny, które są w Forge. Obraz prowadzi do filmu z latarnikiem w 4K.

**Silnik do krótkich filmów, napisany w C++17 i GLSL.** Tę samą scenę potrafi oświetlić jak kamera albo narysować konturem i płaskimi tonami, jak film animowany. Obraz liczą shadery OpenGL 4.5 na karcie graficznej. Kod pochodzi z narzędzi, które powstały przy filmie *Borrowed Time*.

| W świetle, `--path film` | Rysunek, `--path ink` |
|:---:|:---:|
| <a href="images/keeper.jpg"><img src="images/keeper.jpg" alt="Stary latarnik w żółtym sztormiaku, oświetlony mosiężną latarnią w deszczu" width="420"></a> | <a href="images/kite.jpg"><img src="images/kite.jpg" alt="Dziecko w żółtym płaszczu puszcza latawiec, rysunek z konturem i płaskimi tonami" width="420"></a> |
| *The Keeper*, [jeden plik w C++](../src/keeper.cpp) | *The Kite*, [jeden plik w C++](../src/kite.cpp) |

Oba kadry wychodzą prosto z programu, bez modeli i tekstur do pobrania. Pierwsze polecenie buduje Forge i puszcza testy, dwa następne liczą te obrazy.

```powershell
cmake --workflow --preset release
.\build\forge.exe render --scene kite --path ink --width 1920 --height 1080 --out latawiec.png
.\build\forge.exe render --scene keeper --path film --shutter 9 --width 1920 --height 1080 --out latarnik.png
```

Potrzebny jest kompilator C++17, CMake 3.25 i sterownik OpenGL 4.5.

[Demo 1080p60 z muzyką](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Showreel-Music-1080p60.mp4) · [Wydania](https://github.com/DXtR1337/forge-renderer/releases/latest) · [Blender i Three.js](comparison.md) · [Pomiary](performance.md) · [Format sceny](scene-stream.md) · [English](../README.md)

## Ile trwa minuta filmu

Od startu programu do gotowego pliku MP4, z wczytaniem, animacją i kodowaniem. Minuta to 1440 klatek.

<!-- minute-table -->
| Scena | Jak | Rozmiar | Jedna klatka | Minuta filmu z zapisem |
|---|---|---:|---:|---:|
| The Kite | Rysunek, `--path ink` | 1920 × 1080 | 57 ms | **1 min 23 s** |
| The Kite | Rysunek, `--path ink` | 3840 × 2160 | 112 ms | **2 min 43 s** |
| Meridian | Światło, `--path film`, 9 faz migawki | 1920 × 1080 | 141 ms | **3 min 25 s** |
| The Keeper | Światło, `--path film`, 9 faz migawki | 1920 × 1080 | 317 ms | **7 min 45 s** |

Tesla T4, sterownik 580.82.07, Intel(R) Xeon(R) CPU @ 2.00GHz, 8 wątków. H.264, koduje ta sama karta.
<!-- /minute-table -->

Każdy wiersz to jeden przebieg na maszynie, która nie robiła prawie nic innego. Inna scena da inny czas. [Światło w 4K, śledzenie ścieżek i sposób pomiaru](performance.md) · [Surowe dane](benchmarks/minute.json)

```powershell
python benchmarks\minute.py measure .\build\forge.exe
python tools\film.py .\build\forge.exe latawiec.mp4 --scene kite --path ink --frames 1440 --width 1920 --height 1080 --pipe-nv12 --nvenc
```

Pierwsze polecenie mierzy wszystko od nowa, drugie robi jeden z tych filmów. Oba potrzebują Pythona 3.9 i FFmpeg. Bez kodera NVIDIA dodaj `--software` w pierwszym i usuń `--nvenc` z drugiego.

## Rysunek zamiast światła

`--path ink` bierze ze sceny geometrię i nie liczy żadnego transportu światła. Po lewej kadr w świetle, po prawej ten sam kadr narysowany.

![Dziecko z latawcem, po lewej w świetle, po prawej narysowane konturem](images/kite-both.jpg)

Kontur stoi spokojnie, gdy kamera powoli jedzie. Jeden rysunek postaci trwa dwie klatki, a kamera rusza się w każdej. Ta ścieżka ma jedno światło główne, bez odbić i bez rozmycia ruchu. [Palety, grubość kreski i ograniczenia](ink.md)

Forge rysuje też ujęcia nagrane przez inny program, również całe filmy podawane przez potok. [Format nagrania](record.md)

## Scena z Blendera

![Żabnica poluje pod wodą, w pierwszym ujęciu w świetle, w drugim narysowana](images/lure.webp)

*The Lure* to scena z Blendera: szkielet, klucze kształtu, dwie kamery i cztery rodzaje lamp. Forge czyta ją z [jednego pliku GLB](../examples/lure.glb), więc policzysz ją bez Blendera. Drugie polecenie składa film widoczny powyżej i potrzebuje FFmpeg.

```powershell
.\build\forge.exe render --gltf examples/lure.glb --camera Wide --path film --start 20 --width 1920 --height 1080 --out lure.png
.\build\forge.exe film examples/lure.json --out lure.mp4
```

[Dodatek do Blendera 5.2](blender.md) jednym przyciskiem zapisuje Twoją scenę i uruchamia Forge, dla jednego obrazu albo całego filmu. Kamery przypięte do znaczników dzielą film na ujęcia. Po każdym renderze panel wypisuje, czego w obrazie zabrakło, na przykład materiałów proceduralnych albo włosów. Pliki glTF z innych programów też działają: [co Forge czyta, a czego nie](gltf.md), po angielsku. Potrzebny jest program zbudowany z obecnego kodu.

## Co nowego w 0.2.0

Ścieżka `--path film` rysuje widoczność rasteryzacją, zapamiętuje wolne światło, a na końcu traktuje klatkę jak kamera i kopia filmowa. Szybkie jasne rzeczy zostawiają ciągłą smugę zamiast osobnych kopii. Lampy poza ostrością są krążkami. Skóra przepuszcza światło. Powietrze świeci wokół lampy. Każdą z tych rzeczy zmienisz albo wyłączysz jedną liczbą, na przykład `--film grain=.5,smear=0`. Opcja `--look classic` wyłącza cały zestaw.

![Ten sam kadr bez wykończenia i z wykończeniem](images/keeper-look.jpg)

[Wszystkie 18 ustawień](film-look.md) · [Opis wydania](release-0.2.0.md)

![Meridian, mosiężny instrument z ruchomymi pierścieniami](images/meridian.jpg)

## Film z agentem

Pobierz [wersję na Windows](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/forge-0.1.0-windows-x64.zip) lub [na Linuksa](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/forge-0.1.0-linux-x86_64.tar.gz). Te paczki to wersja 0.1.0, bez latarnika, `--path film` i `--pipe-p010`; do nich zbuduj program poleceniami z początku strony. Wypakuj archiwum do katalogu, w którym możesz zapisywać pliki. Poniższe polecenia dla PowerShell sprawdzają koszt na CPU, pokazują wybrane klatki i składają próbną wersję [filmu](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Cut-1080p60.mp4). Do ostatniego kroku potrzebujesz FFmpeg z libx264 w PATH.

```powershell
.\forge.exe plan examples/film.json
.\forge.exe preview examples/film.json
.\forge.exe film examples/film.json --draft
```

Ujęcie może być też narysowane: `"path":"ink"` ustawiasz dla całego filmu albo dla jednego ujęcia, a w polu `ink` podajesz te same ustawienia, co w `--ink`, na przykład `{"line":1.4,"hold":3}`. [Gotowy przykład](../examples/lit-and-drawn.json) przechodzi od latarnika w świetle do rysunku tej samej chwili, a potem do dziecka z latawcem. Do tego potrzebujesz programu zbudowanego z obecnego kodu. [Szczegóły po angielsku](ink.md#in-a-movie)

```powershell
.\build\forge.exe preview examples/lit-and-drawn.json
.\build\forge.exe film examples/lit-and-drawn.json
```

W kliencie MCP uruchom program z argumentami `["mcp","--root","."]`. Agent ma do dyspozycji jedno narzędzie `forge_film`. Te same żądania możesz wpisać w konsoli po `.\forge.exe agent`. Każdy wiersz to oddzielne polecenie.

```jsonl
{"project":{"id":"dial","frames":120,"track":"core","orbit":[-38,1]}}
{"try":[{},{"at":[0.34,0.42],"zoom":1.9},{"roll":-15}],"frame":60}
{"pick":2,"action":"save"}
```

Drugi wiersz pokazuje trzy kadry z tej samej chwili. Trzeci wybiera środkowy i zapisuje projekt. W [teście zmiany światła](film-tests.md) Forge przeliczył 12 klatek i zachował 228. [Opis narzędzia](agent.md) zawiera też cofanie, powtórki od tyłu i limity kosztu.

[Otwórz ciemnię offline](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Darkroom.html). Możesz zmienić moc i barwę lamp, wybrać moment ruchu, zapisać ustawienia i [odzyskać scenę 3D z pliku PNG](lightprint.md). Do ustawień przykładowego zegara pasuje [korekta +0,4 EV](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Meridian-Grade.json).

## Pierwszy kadr na Windowsie

Pobierz archiwum Windows x64 z wydania 0.2.0, wypakuj je i otwórz PowerShell w katalogu z `forge.exe`. Shadery i sceny demonstracyjne są wbudowane w program. To wydanie nie ma jeszcze ścieżki `ink` ani opcji `--gltf`, dla nich zbuduj Forge ze źródeł.

```powershell
.\forge.exe info
.\forge.exe render --scene meridian --out pierwszy.png
.\forge.exe render --scene eclipse --width 1280 --height 720 --spp 32 --out orbita.png
```

Pierwsze polecenie wypisze nazwę karty, wersję sterownika i limity pamięci. Przy pierwszym uruchomieniu sterownik może przez chwilę kompilować shadery. Dwie następne komendy zapiszą pliki PNG. Do nadpisania istniejącego pliku trzeba dodać `--force`.

Na Linuksie użyj `./forge` zamiast `.\forge.exe`. Backend EGL działa też bez monitora. Pełne instrukcje kompilacji są w [README](../README.md#build-from-source).

## Obróć scenę w przeglądarce

[Pobierz Forge Studio](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Studio.html). Otwórz zapisany plik w przeglądarce z WebGL 2. Scena startuje w pauzie. Przeciągnij kadr, ustaw chwilę na suwaku i wybierz **↓ .forge**. Położenie kamery i mechanizmu zapisze się w jednym pliku. Klawisz **G** przełącza pośrednie oświetlenie, a **R** odbicie w podłodze.

Na Tesli T4 przygotowanie światła zajęło 14,83 s. [Zobacz porównanie czterech wariantów](hybrid.md) oraz osobne czasy zapisu plików i pracy przeglądarki.

## Własny model i animacja

```powershell
.\forge.exe render --obj examples\beacon.obj --out model.png
python tools\film.py .\forge.exe obrot.mp4 --obj examples\beacon.obj --frames 192 --fps 24 --spp 24 --shutter 3
```

Podmień plik OBJ na własny model. Forge ustawi go w studiu i wykona ośmiosekundowy oblot. Domyślna oś pionowa to Y. Dla modelu z pionową osią Z dodaj `--up z` w poleceniu `render` lub w skrypcie `film.py`. Nazwy obsługiwanych materiałów znajdziesz w [opisie importu OBJ](../README.md#render-a-model).

Narzędzie do zapisu MP4 wymaga Pythona 3.9 lub nowszego i programu FFmpeg dostępnego w PATH. Klatki trafiają bezpośrednio do kodera. Opcja `--nvenc` korzysta ze sprzętowego kodowania na zgodnej karcie NVIDIA. Z `--path film --pipe-p010` powstanie plik HEVC w 10 bitach.

## Ruch i jakość

| Parametr | Wpływ na obraz |
| --- | --- |
| `--spp 24` | 24 ścieżki światła na piksel. Wyższa wartość ogranicza szum. |
| `--shutter 3` | Trzy chwile w czasie ekspozycji, nieparzysta liczba do 15. Dla równych wag wybierz wielokrotność tej liczby w `--spp`. |
| `--path film` | Szybka ścieżka do ruchu, z wyglądem filmowym. Zacznij od `--shutter 9`. |
| `--path ink` | Rysunek jak w filmie animowanym: kontur, płaskie tony i światło na krawędzi. Bez `--spp` i `--shutter`. [Ustawienia](ink.md) |
| `--exposure 0.5` | Migawka jest otwarta przez połowę czasu klatki. Przy 24 kl./s odpowiada to 1/48 s. |
| `--start 95` | Początek od klatki 95, z zachowaniem czasu animacji i ziarna. Numeracja zaczyna się od zera. |
| `--pfm swiatlo.pfm` | Dodatkowy zapis liniowego RGB przed odszumianiem i krzywą tonalną. |
| `--stats czasy.csv` | Czasy przygotowania pozy, śledzenia promieni, końcowej obróbki i zapisu. |

![Eclipse, zakrzywione promienie nad bazaltowym pomostem](images/eclipse.jpg)

## Własna scena z Pythona

```powershell
python examples\scene.py karta.forge --frames 12 --shutter 3
python tools\inspect_scene.py karta.forge --frames 12 --shutter 3 --json
.\forge.exe render --input karta.forge --frames 12 --shutter 3 --spp 24 --out karta.png
```

[Przykład](../examples/scene.py) generuje teksturę z wycięciami i ruchomy element. Inspektor sprawdza cały plik bez użycia GPU. Przy błędnym rekordzie podaje pozycję w bajtach. Dla danych ruchu wskazuje też numer pozy, klatki i fazy migawki.

## Forge obok Blendera i Three.js

Pomiar opublikowany z wydaniem 0.1.0, 20 grudnia 2026. Na GTX 1080 przy 512 × 288 i 12 próbkach mediana czasu pomiędzy zapisami klatek wyniosła **168 ms w Forge**, 416 ms w Cycles i 877 ms w Three.js ze śledzeniem ścieżek. EEVEE potrzebował 122 ms, a pojedynczy przebieg rastra Three.js razem z przesłaniem obrazu i zapisem pliku 46 ms. Sposób liczenia światła zmienia wygląd obrazu.

31 grudnia wydanie 0.1.0 i obecny kod liczyły to samo zadanie na zmianę, na tej samej karcie, bez pozostałych programów. Oba potrzebowały 113 ms i zapisały te same bajty ([dane](benchmarks/packed-since-0.1.0.json)). Pozostałych programów nie mierzyliśmy ponownie, więc nie zestawiaj z nimi tej liczby.

[Notatnik dla Colaba](https://colab.research.google.com/github/DXtR1337/forge-renderer/blob/v0.1.0/benchmarks/Forge.ipynb) sprawdza urządzenie, kompiluje silnik i porównuje gotowe klatki oraz surowe sumy HDR. Zapisuje wyniki w pliku ZIP. Uruchomienie drugiej komórki z kodem zużywa czas GPU. [Opis testów i trybów](../benchmarks/tuning.md).

[Pobierz porównanie](https://github.com/DXtR1337/forge-renderer/releases/download/v0.1.0/Forge-Meridian.html) i otwórz plik w przeglądarce. Przesuń suwak na tarczy, zmień liczbę próbek i sprawdź czas startu oraz zapis sześciu klatek. Przy 256 próbkach domyślnie liczymy dwie pełne serie. W trzeciej zabrakło wyniku Cycles. Możesz włączyć również tę serię.

## Licencja

[MIT](../LICENSE) pozwala również na użycie komercyjne z zachowaniem informacji o prawach autorskich i treści licencji w kopiach lub istotnych częściach oprogramowania. Sceny demonstracyjne powstały specjalnie do tego wydania.
