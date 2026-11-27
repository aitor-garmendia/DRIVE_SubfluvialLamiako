#include "BlueprintLibraries/TrafficCsvImportLibrary.h"

#include "Misc/FileHelper.h"
#include "Misc/Paths.h"

#include "Framework/Application/SlateApplication.h"

#include "Windows/WindowsHWrapper.h"
#include <commdlg.h>

namespace TrafficCsvInternal
{
	enum class ECsvMetric : uint8
	{
		None,
		Intensity,
		Speed,
		Heavy
	};

	struct FDirectionColumnSet
	{
		FString DirectionName;

		int32 IntensityColumn = INDEX_NONE;
		int32 SpeedColumn = INDEX_NONE;
		int32 HeavyColumn = INDEX_NONE;
	};

	struct FHeaderInfo
	{
		bool bValid = false;

		int32 DataStartLine = 0;
		int32 DateColumn = 0;

		TArray<FDirectionColumnSet> DirectionColumns;
	};

	static FString CleanCell(const FString& InValue)
	{
		FString Result = InValue;

		Result.ReplaceInline(TEXT("\r"), TEXT(""));
		Result.ReplaceInline(TEXT("\n"), TEXT(""));
		Result.ReplaceInline(TEXT("\t"), TEXT(" "));
		Result.ReplaceInline(TEXT("\xFEFF"), TEXT(""));

		Result.TrimStartAndEndInline();

		if (Result.StartsWith(TEXT("\"")) && Result.EndsWith(TEXT("\"")) && Result.Len() >= 2)
		{
			Result = Result.Mid(1, Result.Len() - 2);
			Result.ReplaceInline(TEXT("\"\""), TEXT("\""));
			Result.TrimStartAndEndInline();
		}

		return Result;
	}

	static void CollapseSpacesInline(FString& Text)
	{
		while (Text.Contains(TEXT("  ")))
		{
			Text.ReplaceInline(TEXT("  "), TEXT(" "));
		}
	}

	static FString NormalizeForMatch(const FString& InValue)
	{
		FString Result = CleanCell(InValue).ToLower();

		Result.ReplaceInline(TEXT("á"), TEXT("a"));
		Result.ReplaceInline(TEXT("à"), TEXT("a"));
		Result.ReplaceInline(TEXT("ä"), TEXT("a"));
		Result.ReplaceInline(TEXT("â"), TEXT("a"));

		Result.ReplaceInline(TEXT("é"), TEXT("e"));
		Result.ReplaceInline(TEXT("è"), TEXT("e"));
		Result.ReplaceInline(TEXT("ë"), TEXT("e"));
		Result.ReplaceInline(TEXT("ê"), TEXT("e"));

		Result.ReplaceInline(TEXT("í"), TEXT("i"));
		Result.ReplaceInline(TEXT("ì"), TEXT("i"));
		Result.ReplaceInline(TEXT("ï"), TEXT("i"));
		Result.ReplaceInline(TEXT("î"), TEXT("i"));

		Result.ReplaceInline(TEXT("ó"), TEXT("o"));
		Result.ReplaceInline(TEXT("ò"), TEXT("o"));
		Result.ReplaceInline(TEXT("ö"), TEXT("o"));
		Result.ReplaceInline(TEXT("ô"), TEXT("o"));

		Result.ReplaceInline(TEXT("ú"), TEXT("u"));
		Result.ReplaceInline(TEXT("ù"), TEXT("u"));
		Result.ReplaceInline(TEXT("ü"), TEXT("u"));
		Result.ReplaceInline(TEXT("û"), TEXT("u"));

		Result.ReplaceInline(TEXT("ñ"), TEXT("n"));

		Result.ReplaceInline(TEXT("_"), TEXT(" "));
		Result.ReplaceInline(TEXT("-"), TEXT(" "));
		Result.ReplaceInline(TEXT(":"), TEXT(" "));
		Result.ReplaceInline(TEXT("("), TEXT(" "));
		Result.ReplaceInline(TEXT(")"), TEXT(" "));

		CollapseSpacesInline(Result);
		Result.TrimStartAndEndInline();

		return Result;
	}

	static bool ContainsAny(const FString& NormalizedValue, const TArray<FString>& Words)
	{
		for (const FString& Word : Words)
		{
			if (NormalizedValue.Contains(Word))
			{
				return true;
			}
		}

		return false;
	}

	static ECsvMetric DetectMetric(const FString& HeaderCell)
	{
		const FString Normalized = NormalizeForMatch(HeaderCell);

		if (ContainsAny(Normalized, { TEXT("pesados"), TEXT("pesado"), TEXT("heavy"), TEXT("truck"), TEXT("trucks"), TEXT("camiones"), TEXT("camion"), TEXT("hgv") }))
		{
			return ECsvMetric::Heavy;
		}

		if (ContainsAny(Normalized, { TEXT("velocidad"), TEXT("speed"), TEXT("kmh"), TEXT("km h"), TEXT("km/h") }))
		{
			return ECsvMetric::Speed;
		}

		if (ContainsAny(Normalized, { TEXT("intensidad"), TEXT("intensity"), TEXT("veh h"), TEXT("veh/h"), TEXT("vehiculos h"), TEXT("vehiculos/h") }))
		{
			return ECsvMetric::Intensity;
		}

		return ECsvMetric::None;
	}

	static bool LooksLikeDateHeader(const FString& HeaderCell)
	{
		const FString Normalized = NormalizeForMatch(HeaderCell);

		return ContainsAny(Normalized, {
			TEXT("fecha"),
			TEXT("date"),
			TEXT("hora"),
			TEXT("time"),
			TEXT("datetime"),
			TEXT("fecha hora")
		});
	}

	static void RemoveTokenInsensitive(FString& Text, const FString& Token)
	{
		Text = Text.Replace(*Token, TEXT(""), ESearchCase::IgnoreCase);
	}

	static FString ExtractDirectionName(const FString& HeaderCell)
	{
		FString Direction = CleanCell(HeaderCell);

		const TArray<FString> TokensToRemove =
		{
			TEXT("Intensidad"),
			TEXT("intensidad"),
			TEXT("Intensity"),
			TEXT("intensity"),

			TEXT("Velocidad"),
			TEXT("velocidad"),
			TEXT("Speed"),
			TEXT("speed"),

			TEXT("Pesados"),
			TEXT("pesados"),
			TEXT("Pesado"),
			TEXT("pesado"),
			TEXT("Heavy"),
			TEXT("heavy"),
			TEXT("Truck"),
			TEXT("truck"),
			TEXT("Trucks"),
			TEXT("trucks"),
			TEXT("Camiones"),
			TEXT("camiones"),
			TEXT("Camion"),
			TEXT("camion"),

			TEXT("veh/h"),
			TEXT("Veh/h"),
			TEXT("vehiculos/h"),
			TEXT("Vehiculos/h"),
			TEXT("vehículos/h"),
			TEXT("Vehículos/h"),
			TEXT("por hora"),
			TEXT("Por hora"),

			TEXT("km/h"),
			TEXT("Km/h"),
			TEXT("KM/H"),
			TEXT("kmh"),
			TEXT("Kmh"),
			TEXT("KMH"),

			TEXT("("),
			TEXT(")"),
			TEXT(":")
		};

		for (const FString& Token : TokensToRemove)
		{
			RemoveTokenInsensitive(Direction, Token);
		}

		Direction.ReplaceInline(TEXT("_"), TEXT(" "));
		Direction.ReplaceInline(TEXT("-"), TEXT(" "));

		CollapseSpacesInline(Direction);
		Direction.TrimStartAndEndInline();

		return Direction;
	}

	static int32 CountDelimiterOutsideQuotes(const FString& Line, TCHAR Delimiter)
	{
		int32 Count = 0;
		bool bInQuotes = false;

		for (int32 i = 0; i < Line.Len(); ++i)
		{
			const TCHAR C = Line[i];

			if (C == TEXT('"'))
			{
				if (bInQuotes && i + 1 < Line.Len() && Line[i + 1] == TEXT('"'))
				{
					++i;
				}
				else
				{
					bInQuotes = !bInQuotes;
				}
			}
			else if (C == Delimiter && !bInQuotes)
			{
				++Count;
			}
		}

		return Count;
	}

	static TCHAR DetectDelimiter(const TArray<FString>& Lines)
	{
		int32 SemicolonScore = 0;
		int32 CommaScore = 0;

		const int32 MaxLinesToCheck = FMath::Min(10, Lines.Num());

		for (int32 i = 0; i < MaxLinesToCheck; ++i)
		{
			const FString Line = Lines[i].TrimStartAndEnd();

			if (Line.IsEmpty())
			{
				continue;
			}

			SemicolonScore += CountDelimiterOutsideQuotes(Line, TEXT(';'));
			CommaScore += CountDelimiterOutsideQuotes(Line, TEXT(','));
		}

		return SemicolonScore >= CommaScore ? TEXT(';') : TEXT(',');
	}

	static TArray<FString> SplitCsvLine(const FString& Line, TCHAR Delimiter)
	{
		TArray<FString> Cells;

		FString CurrentCell;
		bool bInQuotes = false;

		for (int32 i = 0; i < Line.Len(); ++i)
		{
			const TCHAR C = Line[i];

			if (C == TEXT('"'))
			{
				if (bInQuotes && i + 1 < Line.Len() && Line[i + 1] == TEXT('"'))
				{
					CurrentCell.AppendChar(TEXT('"'));
					++i;
				}
				else
				{
					bInQuotes = !bInQuotes;
				}
			}
			else if (C == Delimiter && !bInQuotes)
			{
				Cells.Add(CleanCell(CurrentCell));
				CurrentCell.Reset();
			}
			else
			{
				CurrentCell.AppendChar(C);
			}
		}

		Cells.Add(CleanCell(CurrentCell));

		return Cells;
	}

	static FString GetCellSafe(const TArray<FString>& Cells, int32 Index)
	{
		return Cells.IsValidIndex(Index) ? Cells[Index] : FString();
	}

	static bool IsGenericDirectionHeader(const FString& Value)
{
	const FString Normalized = NormalizeForMatch(Value);

	return Normalized == TEXT("sentido") ||
		Normalized == TEXT("direccion") ||
		Normalized == TEXT("direction");
}

static bool IsUsableDirectionName(const FString& Value)
{
	const FString Cleaned = CleanCell(Value);

	if (Cleaned.IsEmpty())
	{
		return false;
	}

	if (LooksLikeDateHeader(Cleaned))
	{
		return false;
	}

	if (DetectMetric(Cleaned) != ECsvMetric::None)
	{
		return false;
	}

	if (IsGenericDirectionHeader(Cleaned))
	{
		return false;
	}

	return true;
}

static FString MetricToHeaderName(ECsvMetric Metric)
{
	switch (Metric)
	{
	case ECsvMetric::Intensity:
		return TEXT("Intensidad");

	case ECsvMetric::Speed:
		return TEXT("Velocidad");

	case ECsvMetric::Heavy:
		return TEXT("Pesados");

	default:
		return TEXT("");
	}
}

static FString FindDirectionNameNearColumn(
	const TArray<FString>& FilledTopRow,
	int32 ColumnIndex,
	ECsvMetric Metric)
{
	const FString CurrentTop = GetCellSafe(FilledTopRow, ColumnIndex);

	if (IsUsableDirectionName(CurrentTop))
	{
		return CleanCell(CurrentTop);
	}

	// Caso típico de tu CSV:
	// ;SENTIDO;BILBAO
	// ;INTENSIDAD;VELOCIDAD
	//
	// Para la columna INTENSIDAD, el nombre del sentido está a la derecha.
	if (Metric == ECsvMetric::Intensity)
	{
		const FString RightTop = GetCellSafe(FilledTopRow, ColumnIndex + 1);

		if (IsUsableDirectionName(RightTop))
		{
			return CleanCell(RightTop);
		}
	}

	// Para la columna VELOCIDAD, normalmente el nombre del sentido está en la propia columna.
	// Si no, probamos izquierda.
	if (Metric == ECsvMetric::Speed)
	{
		const FString LeftTop = GetCellSafe(FilledTopRow, ColumnIndex - 1);

		if (IsUsableDirectionName(LeftTop))
		{
			return CleanCell(LeftTop);
		}
	}

	// Búsqueda de seguridad alrededor de la columna.
	const int32 Offsets[] = { 1, -1, 2, -2 };

	for (int32 Offset : Offsets)
	{
		const FString Candidate = GetCellSafe(FilledTopRow, ColumnIndex + Offset);

		if (IsUsableDirectionName(Candidate))
		{
			return CleanCell(Candidate);
		}
	}

	return FString();
}

    static TArray<FString> CombineHeaderRows(const TArray<FString>& TopRow, const TArray<FString>& BottomRow)
    {
        TArray<FString> Result;

        const int32 MaxColumns = FMath::Max(TopRow.Num(), BottomRow.Num());
        Result.Reserve(MaxColumns);

        // Primero rellenamos las celdas vacías de la fila superior.
        // Esto sirve para casos como:
        // ;PESADOS;;
        // ;BILBAO;SANTURTZI;
        TArray<FString> FilledTopRow;
        FilledTopRow.SetNum(MaxColumns);

        FString CurrentGroup;

        for (int32 Col = 0; Col < MaxColumns; ++Col)
        {
            FString Top = GetCellSafe(TopRow, Col);

            if (!Top.IsEmpty())
            {
                CurrentGroup = Top;
                FilledTopRow[Col] = Top;
            }
            else
            {
                FilledTopRow[Col] = CurrentGroup;
            }
        }

        for (int32 Col = 0; Col < MaxColumns; ++Col)
        {
            const FString Top = GetCellSafe(FilledTopRow, Col);
            const FString Bottom = GetCellSafe(BottomRow, Col);

            if (LooksLikeDateHeader(Top) || LooksLikeDateHeader(Bottom))
            {
                Result.Add(TEXT("Fecha"));
                continue;
            }

            const ECsvMetric BottomMetric = DetectMetric(Bottom);
            const ECsvMetric TopMetric = DetectMetric(Top);

            // Caso:
            // ;SENTIDO;BILBAO;SENTIDO;SANTURTZI
            // Fecha;INTENSIDAD;VELOCIDAD;INTENSIDAD;VELOCIDAD
            //
            // Aquí la métrica está abajo y el sentido está arriba cerca.
            if (BottomMetric == ECsvMetric::Intensity || BottomMetric == ECsvMetric::Speed)
            {
                const FString DirectionName = FindDirectionNameNearColumn(
                    FilledTopRow,
                    Col,
                    BottomMetric
                );

                if (!DirectionName.IsEmpty())
                {
                    Result.Add(MetricToHeaderName(BottomMetric) + TEXT(" ") + DirectionName);
                    continue;
                }
            }

            // Caso:
            // ;PESADOS;;
            // ;BILBAO;SANTURTZI;
            //
            // Aquí la métrica está arriba y el sentido está abajo.
            if (TopMetric == ECsvMetric::Heavy && IsUsableDirectionName(Bottom))
            {
                Result.Add(TEXT("Pesados ") + CleanCell(Bottom));
                continue;
            }

            // Caso genérico:
            // Arriba métrica, abajo sentido.
            if (TopMetric != ECsvMetric::None && IsUsableDirectionName(Bottom))
            {
                Result.Add(MetricToHeaderName(TopMetric) + TEXT(" ") + CleanCell(Bottom));
                continue;
            }

            // Caso genérico:
            // Arriba sentido, abajo métrica.
            if (BottomMetric != ECsvMetric::None && IsUsableDirectionName(Top))
            {
                Result.Add(MetricToHeaderName(BottomMetric) + TEXT(" ") + CleanCell(Top));
                continue;
            }

            // Fallback por si viene una cabecera ya normal.
            FString Combined;

            if (!Top.IsEmpty() && !Bottom.IsEmpty())
            {
                Combined = Top + TEXT(" ") + Bottom;
            }
            else if (!Top.IsEmpty())
            {
                Combined = Top;
            }
            else
            {
                Combined = Bottom;
            }

            Combined.TrimStartAndEndInline();
            Result.Add(Combined);
        }

        return Result;
    }

	static int32 FindDirectionColumnSetIndex(const TArray<FDirectionColumnSet>& DirectionColumns, const FString& DirectionName)
	{
		for (int32 i = 0; i < DirectionColumns.Num(); ++i)
		{
			if (DirectionColumns[i].DirectionName.Equals(DirectionName, ESearchCase::IgnoreCase))
			{
				return i;
			}
		}

		return INDEX_NONE;
	}

	static int32 FindDateColumn(const TArray<FString>& HeaderCells)
	{
		for (int32 i = 0; i < HeaderCells.Num(); ++i)
		{
			if (LooksLikeDateHeader(HeaderCells[i]))
			{
				return i;
			}
		}

		return 0;
	}

	static TArray<FDirectionColumnSet> BuildDirectionColumnSets(const TArray<FString>& HeaderCells)
	{
		TArray<FDirectionColumnSet> DirectionColumns;

		for (int32 Col = 0; Col < HeaderCells.Num(); ++Col)
		{
			const FString HeaderCell = HeaderCells[Col];

			const ECsvMetric Metric = DetectMetric(HeaderCell);

			if (Metric == ECsvMetric::None)
			{
				continue;
			}

			const FString DirectionName = ExtractDirectionName(HeaderCell);

			if (DirectionName.IsEmpty())
			{
				continue;
			}

			int32 DirectionIndex = FindDirectionColumnSetIndex(DirectionColumns, DirectionName);

			if (DirectionIndex == INDEX_NONE)
			{
				FDirectionColumnSet NewSet;
				NewSet.DirectionName = DirectionName;

				DirectionIndex = DirectionColumns.Add(NewSet);
			}

			FDirectionColumnSet& ColumnSet = DirectionColumns[DirectionIndex];

			switch (Metric)
			{
			case ECsvMetric::Intensity:
				ColumnSet.IntensityColumn = Col;
				break;

			case ECsvMetric::Speed:
				ColumnSet.SpeedColumn = Col;
				break;

			case ECsvMetric::Heavy:
				ColumnSet.HeavyColumn = Col;
				break;

			default:
				break;
			}
		}

		DirectionColumns.RemoveAll([](const FDirectionColumnSet& ColumnSet)
		{
			return ColumnSet.IntensityColumn == INDEX_NONE;
		});

		return DirectionColumns;
	}

	static int32 GetHeaderScore(const FHeaderInfo& HeaderInfo)
	{
		if (!HeaderInfo.bValid)
		{
			return 0;
		}

		int32 Score = HeaderInfo.DirectionColumns.Num() * 100;

		for (const FDirectionColumnSet& ColumnSet : HeaderInfo.DirectionColumns)
		{
			if (ColumnSet.IntensityColumn != INDEX_NONE)
			{
				Score += 10;
			}

			if (ColumnSet.SpeedColumn != INDEX_NONE)
			{
				Score += 5;
			}

			if (ColumnSet.HeavyColumn != INDEX_NONE)
			{
				Score += 5;
			}
		}

		return Score;
	}

	static FHeaderInfo MakeHeaderInfoFromCells(
		const TArray<FString>& HeaderCells,
		int32 DataStartLine)
	{
		FHeaderInfo HeaderInfo;

		HeaderInfo.DirectionColumns = BuildDirectionColumnSets(HeaderCells);
		HeaderInfo.DateColumn = FindDateColumn(HeaderCells);
		HeaderInfo.DataStartLine = DataStartLine;
		HeaderInfo.bValid = HeaderInfo.DirectionColumns.Num() > 0;

		return HeaderInfo;
	}

	static FHeaderInfo DetectHeaderInfo(const TArray<FString>& Lines, TCHAR Delimiter)
	{
		FHeaderInfo BestHeader;
		int32 BestScore = 0;

		const int32 MaxLinesToScan = FMath::Min(12, Lines.Num());

		for (int32 LineIndex = 0; LineIndex < MaxLinesToScan; ++LineIndex)
		{
			const TArray<FString> CurrentCells = SplitCsvLine(Lines[LineIndex], Delimiter);

			{
				const FHeaderInfo Candidate = MakeHeaderInfoFromCells(CurrentCells, LineIndex + 1);
				const int32 CandidateScore = GetHeaderScore(Candidate);

				if (CandidateScore > BestScore)
				{
					BestHeader = Candidate;
					BestScore = CandidateScore;
				}
			}

			if (LineIndex > 0)
			{
				const TArray<FString> PreviousCells = SplitCsvLine(Lines[LineIndex - 1], Delimiter);
				const TArray<FString> CombinedCells = CombineHeaderRows(PreviousCells, CurrentCells);

				const FHeaderInfo Candidate = MakeHeaderInfoFromCells(CombinedCells, LineIndex + 1);
				const int32 CandidateScore = GetHeaderScore(Candidate);

				if (CandidateScore > BestScore)
				{
					BestHeader = Candidate;
					BestScore = CandidateScore;
				}
			}

			if (LineIndex + 1 < Lines.Num())
			{
				const TArray<FString> NextCells = SplitCsvLine(Lines[LineIndex + 1], Delimiter);
				const TArray<FString> CombinedCells = CombineHeaderRows(CurrentCells, NextCells);

				const FHeaderInfo Candidate = MakeHeaderInfoFromCells(CombinedCells, LineIndex + 2);
				const int32 CandidateScore = GetHeaderScore(Candidate);

				if (CandidateScore > BestScore)
				{
					BestHeader = Candidate;
					BestScore = CandidateScore;
				}
			}
		}

		return BestHeader;
	}

	static bool ParseInteger(const FString& Text, int32& OutValue)
	{
		if (Text.IsEmpty())
		{
			return false;
		}

		OutValue = FCString::Atoi(*Text);
		return true;
	}

	static bool ParseDateTimeCell(const FString& InCell, FDateTime& OutDateTime)
	{
		FString Value = CleanCell(InCell);

		if (Value.IsEmpty())
		{
			return false;
		}

		Value.ReplaceInline(TEXT("\""), TEXT(""));
		Value.ReplaceInline(TEXT("\t"), TEXT(" "));
		CollapseSpacesInline(Value);
		Value.TrimStartAndEndInline();

		FDateTime ParsedDateTime;

		if (FDateTime::Parse(Value, ParsedDateTime))
		{
			OutDateTime = ParsedDateTime;
			return true;
		}

		TArray<FString> Parts;
		Value.ParseIntoArrayWS(Parts);

		if (Parts.Num() == 0)
		{
			return false;
		}

		FString DatePart = Parts[0];
		FString TimePart = Parts.Num() > 1 ? Parts[1] : TEXT("0:00");

		int32 Day = 0;
		int32 Month = 0;
		int32 Year = 0;

		TArray<FString> DatePieces;

		if (DatePart.Contains(TEXT("/")))
		{
			DatePart.ParseIntoArray(DatePieces, TEXT("/"), true);

			if (DatePieces.Num() != 3)
			{
				return false;
			}

			if (!ParseInteger(DatePieces[0], Day) ||
				!ParseInteger(DatePieces[1], Month) ||
				!ParseInteger(DatePieces[2], Year))
			{
				return false;
			}
		}
		else if (DatePart.Contains(TEXT("-")))
		{
			DatePart.ParseIntoArray(DatePieces, TEXT("-"), true);

			if (DatePieces.Num() != 3)
			{
				return false;
			}

			if (DatePieces[0].Len() == 4)
			{
				if (!ParseInteger(DatePieces[0], Year) ||
					!ParseInteger(DatePieces[1], Month) ||
					!ParseInteger(DatePieces[2], Day))
				{
					return false;
				}
			}
			else
			{
				if (!ParseInteger(DatePieces[0], Day) ||
					!ParseInteger(DatePieces[1], Month) ||
					!ParseInteger(DatePieces[2], Year))
				{
					return false;
				}
			}
		}
		else
		{
			return false;
		}

		int32 Hour = 0;
		int32 Minute = 0;
		int32 Second = 0;

		TArray<FString> TimePieces;
		TimePart.ParseIntoArray(TimePieces, TEXT(":"), true);

		if (TimePieces.Num() >= 1)
		{
			ParseInteger(TimePieces[0], Hour);
		}

		if (TimePieces.Num() >= 2)
		{
			ParseInteger(TimePieces[1], Minute);
		}

		if (TimePieces.Num() >= 3)
		{
			ParseInteger(TimePieces[2], Second);
		}

		if (Year < 100)
		{
			Year += 2000;
		}

		if (Year < 1 || Month < 1 || Month > 12 || Day < 1 || Day > 31)
		{
			return false;
		}

		if (Hour < 0 || Hour > 23 || Minute < 0 || Minute > 59 || Second < 0 || Second > 59)
		{
			return false;
		}

		OutDateTime = FDateTime(Year, Month, Day, Hour, Minute, Second);
		return true;
	}

	static float ParseFloatCell(const FString& InCell)
	{
		FString Value = CleanCell(InCell);

		Value.ReplaceInline(TEXT(" "), TEXT(""));
		Value.ReplaceInline(TEXT("\t"), TEXT(""));
		Value.ReplaceInline(TEXT("%"), TEXT(""));

		if (Value.IsEmpty())
		{
			return 0.f;
		}

		const int32 LastComma = Value.Find(TEXT(","), ESearchCase::IgnoreCase, ESearchDir::FromEnd);
		const int32 LastDot = Value.Find(TEXT("."), ESearchCase::IgnoreCase, ESearchDir::FromEnd);

		if (LastComma != INDEX_NONE && LastDot == INDEX_NONE)
		{
			Value.ReplaceInline(TEXT(","), TEXT("."));
		}
		else if (LastComma != INDEX_NONE && LastDot != INDEX_NONE)
		{
			if (LastComma > LastDot)
			{
				Value.ReplaceInline(TEXT("."), TEXT(""));
				Value.ReplaceInline(TEXT(","), TEXT("."));
			}
			else
			{
				Value.ReplaceInline(TEXT(","), TEXT(""));
			}
		}

		return FCString::Atof(*Value);
	}

	static FString MakeSlotLabel(const FDateTime& DateTime)
	{
		const FDateTime EndDateTime = DateTime + FTimespan::FromHours(1);

		return FString::Printf(
			TEXT("%s - %s"),
			*DateTime.ToString(TEXT("%d/%m/%Y %H:%M")),
			*EndDateTime.ToString(TEXT("%H:%M"))
		);
	}
}

bool UTrafficCsvImportLibrary::OpenTrafficCsvDialog(FString& OutFilePath)
{
	OutFilePath.Reset();

	constexpr int32 BufferSize = 4096;
	wchar_t FileBuffer[BufferSize] = { 0 };

	OPENFILENAMEW OpenFileName;
	ZeroMemory(&OpenFileName, sizeof(OpenFileName));
	OpenFileName.lStructSize = sizeof(OpenFileName);
	
	// put window in front
	if (GEngine && GEngine->GameViewport && GEngine->GameViewport->GetWindow().IsValid())
		if (TSharedPtr<FGenericWindow> NativeWindow = GEngine->GameViewport->GetWindow()->GetNativeWindow())
			OpenFileName.hwndOwner = (HWND)NativeWindow->GetOSWindowHandle();

	OpenFileName.lpstrFile = FileBuffer;
	OpenFileName.nMaxFile = BufferSize;

	// set project direction as start point
	FString InitialDir = FPaths::ProjectDir();
	OpenFileName.lpstrInitialDir = *InitialDir;

	// only allow .csv
	OpenFileName.lpstrFilter = L"CSV (*.csv)\0*.csv\0Todos los archivos (*.*)\0*.*\0";
	OpenFileName.nFilterIndex = 1;
	OpenFileName.lpstrTitle = L"Importar CSV de tráfico";
	OpenFileName.Flags = OFN_PATHMUSTEXIST | OFN_FILEMUSTEXIST | OFN_NOCHANGEDIR;

	// get path
	if (GetOpenFileNameW(&OpenFileName) == BOOL(true))
	{
		OutFilePath = FString(OpenFileName.lpstrFile);
		return true;
	}

	return false;
}

bool UTrafficCsvImportLibrary::LoadTrafficCsvFile(
	const FString& FilePath,
	TArray<FTrafficCsvHourRow>& OutRows,
	FString& OutError)
{
	using namespace TrafficCsvInternal;

	OutRows.Reset();
	OutError.Reset();

	if (FilePath.IsEmpty())
	{
		OutError = TEXT("No se ha seleccionado ningún archivo CSV.");
		return false;
	}

	if (!FPaths::FileExists(FilePath))
	{
		OutError = FString::Printf(TEXT("No existe el archivo CSV: %s"), *FilePath);
		return false;
	}

	TArray<FString> Lines;

	if (!FFileHelper::LoadFileToStringArray(Lines, *FilePath))
	{
		OutError = FString::Printf(TEXT("No se ha podido leer el archivo CSV: %s"), *FilePath);
		return false;
	}

	if (Lines.Num() == 0)
	{
		OutError = TEXT("El archivo CSV está vacío.");
		return false;
	}

	const TCHAR Delimiter = DetectDelimiter(Lines);
	const FHeaderInfo HeaderInfo = DetectHeaderInfo(Lines, Delimiter);

	if (!HeaderInfo.bValid)
	{
		OutError =
			TEXT("No se han podido detectar columnas válidas. ")
			TEXT("El CSV debe tener cabeceras tipo 'Intensidad Madrid', 'Velocidad Madrid', 'Pesados Madrid'.");
		return false;
	}

	for (int32 LineIndex = HeaderInfo.DataStartLine; LineIndex < Lines.Num(); ++LineIndex)
	{
		const FString RawLine = Lines[LineIndex].TrimStartAndEnd();

		if (RawLine.IsEmpty())
		{
			continue;
		}

		const TArray<FString> Cells = SplitCsvLine(RawLine, Delimiter);

		FDateTime RowDateTime;

		if (!ParseDateTimeCell(GetCellSafe(Cells, HeaderInfo.DateColumn), RowDateTime))
		{
			continue;
		}

		FTrafficCsvHourRow NewRow;
		NewRow.DateTime = RowDateTime;
		NewRow.SlotLabel = MakeSlotLabel(RowDateTime);

		for (const FDirectionColumnSet& ColumnSet : HeaderInfo.DirectionColumns)
		{
			if (ColumnSet.DirectionName.IsEmpty() || ColumnSet.IntensityColumn == INDEX_NONE)
			{
				continue;
			}

			FTrafficCsvDirectionValues DirectionValues;
			DirectionValues.DirectionName = ColumnSet.DirectionName;
			DirectionValues.Intensity = ParseFloatCell(GetCellSafe(Cells, ColumnSet.IntensityColumn));
			DirectionValues.Speed = ColumnSet.SpeedColumn != INDEX_NONE
				? ParseFloatCell(GetCellSafe(Cells, ColumnSet.SpeedColumn))
				: 0.f;
			DirectionValues.Heavy = ColumnSet.HeavyColumn != INDEX_NONE
				? ParseFloatCell(GetCellSafe(Cells, ColumnSet.HeavyColumn))
				: 0.f;

			DirectionValues.Intensity = FMath::Max(0.f, DirectionValues.Intensity);
			DirectionValues.Heavy = FMath::Clamp(DirectionValues.Heavy, 0.f, DirectionValues.Intensity);
			DirectionValues.Speed = FMath::Max(0.f, DirectionValues.Speed);

			NewRow.Directions.Add(DirectionValues);
		}

		if (NewRow.Directions.Num() > 0)
		{
			OutRows.Add(NewRow);
		}
	}

	OutRows.Sort([](const FTrafficCsvHourRow& A, const FTrafficCsvHourRow& B)
	{
		return A.DateTime < B.DateTime;
	});

	if (OutRows.Num() == 0)
	{
		OutError =
			TEXT("El CSV se ha leído, pero no se han encontrado filas válidas con fecha y datos de intensidad.");
		return false;
	}

	return true;
}

void UTrafficCsvImportLibrary::GetAvailableCsvDirections(
	const TArray<FTrafficCsvHourRow>& Rows,
	TArray<FString>& OutDirections)
{
	OutDirections.Reset();

	for (const FTrafficCsvHourRow& Row : Rows)
	{
		for (const FTrafficCsvDirectionValues& DirectionValues : Row.Directions)
		{
			if (!DirectionValues.DirectionName.IsEmpty())
			{
				OutDirections.AddUnique(DirectionValues.DirectionName);
			}
		}

		if (OutDirections.Num() > 0)
		{
			return;
		}
	}
}

bool UTrafficCsvImportLibrary::GetValuesForDirectionName(
	const FTrafficCsvHourRow& Row,
	const FString& DirectionName,
	float& OutIntensity,
	float& OutHeavy,
	float& OutSpeed)
{
	OutIntensity = 0.f;
	OutHeavy = 0.f;
	OutSpeed = 0.f;

	if (DirectionName.IsEmpty())
	{
		return false;
	}

	for (const FTrafficCsvDirectionValues& DirectionValues : Row.Directions)
	{
		if (DirectionValues.DirectionName.Equals(DirectionName, ESearchCase::IgnoreCase))
		{
			OutIntensity = DirectionValues.Intensity;
			OutHeavy = DirectionValues.Heavy;
			OutSpeed = DirectionValues.Speed;
			return true;
		}
	}

	return false;
}