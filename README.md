# OpenCrosshair

Открытый оверлей-прицел для Windows с окном настроек.

## Возможности

- прозрачный оверлей поверх всех окон, клики проходят сквозь него;
- принудительный top-most с периодическим подтверждением;
- окно настроек при запуске, из трея или по горячей клавише;
- стили, цвета, размеры, непрозрачность, выбор монитора;
- смещение прицела от центра по X/Y;
- живой предпросмотр;
- настройка глобальных горячих клавиш с клавиатуры;
- профили в формате JSON.

## Варианты

| Версия | Каталог | Требования |
|---|---|---|
| C++ (рекомендуется) | `cpp/` | Windows x64, MSVC и Windows SDK |
| Python | `open_crosshair.py` | Python 3, PySide6, pynput |

## Сборка C++-версии

```bat
cmake -S cpp -B cpp\build -G "Visual Studio 18 2026" -A x64
cmake --build cpp\build --config Release
```

Готовый файл: `cpp\dist\OpenCrosshair.exe`. Рядом с EXE размещаются папка
`profiles/` и файл `active_profile.txt`. Дополнительные DLL не требуются.

Проверки:

```bat
ctest --test-dir cpp\build -C Release --output-on-failure
```

## Запуск Python-версии

```bat
pip install PySide6 pynput
python open_crosshair.py
python open_crosshair.py --profile sniper
python open_crosshair.py --no-settings
python open_crosshair.py --list-monitors
```

## Горячие клавиши по умолчанию

| Клавиша | Действие |
|---|---|
| `F9` | показать / скрыть прицел |
| `F10` | открыть настройки |
| `F11` | следующий стиль |
| `F12` | следующий цвет |
| `Ctrl+F12` | выход |

Комбинации настраиваются на вкладке «Хоткеи» и сохраняются в профиле.

## Стили прицела

`cross`, `cross_dot`, `dot`, `circle`, `circle_dot`, `none`.

## Профили

Профили — UTF-8 JSON в папке `profiles/`. Активное имя хранится в
`active_profile.txt`. Недостающие поля берутся из значений по умолчанию.

## Лицензия

MIT, см. [LICENSE](LICENSE).

## Ограничения

Приложение не работает поверх эксклюзивного полноэкранного режима некоторых
игр; в этом случае используйте оконный или безрамочный режим.
