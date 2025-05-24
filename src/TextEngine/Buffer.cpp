#include "Buffer.hpp"
#include "Basics/StrBuilder.hpp"
#include <stdio.h>
#include <assert.h>

struct piece_table_index
{
    usz PieceIndex;
    usz PieceOffset; // starting offset into the buffer
};

struct fracture_piece_table_index
{
    piece_table_index Pre;
    piece_table_index Post;
};

static buffer_piece_table _PieceTable_Create()
{
    buffer_piece_table Result = {};
    return Result;
}

static void _PieceTable_Destroy(buffer_piece_table *PieceTable)
{
    PieceTable->Pieces.Destroy();
}

// Converts an index in the buffer to an index in the piece table
static piece_table_index _PieceTable_Index(buffer_piece_table *PieceTable, usz OffsetAt)
{
    piece_table_index Result = {};
    usz Offset = 0;
    for (usz I = 0; I < PieceTable->Pieces.Count(); I++)
    {
        buffer_piece *Piece = PieceTable->Pieces.Get(I);
        Result.PieceIndex = I;
        Result.PieceOffset = Offset;
        Offset += Piece->Length;
        if (Offset >= OffsetAt)
        {
            break;
        }
    }
    return Result;
}

// Converts an index in the buffer to an index in the piece table
static piece_table_index _PieceTable_Index2(buffer_piece_table *PieceTable, usz OffsetAt)
{
    piece_table_index Result = {};
    usz Offset = 0;
    for (usz I = 0; I < PieceTable->Pieces.Count(); I++)
    {
        buffer_piece *Piece = PieceTable->Pieces.Get(I);
        Result.PieceIndex = I;
        Result.PieceOffset = Offset;
        Offset += Piece->Length;
        if (Offset > OffsetAt)
        {
            break;
        }
    }
    return Result;
}

void _PieceTable_Insert(buffer_piece_table *PieceTable, buffer_piece Piece, usz Offset)
{
    piece_table_index TBLIndex = _PieceTable_Index(PieceTable, Offset);
    buffer_piece *OtherPiece = PieceTable->Pieces.Get(TBLIndex.PieceIndex);

    usz RelativeOffset = Offset - TBLIndex.PieceOffset;

    // Extend the existing piece if that works
    if (
        OtherPiece->Type == Piece.Type
        && Offset == TBLIndex.PieceOffset+OtherPiece->Length 
        && Piece.Index == OtherPiece->Index+OtherPiece->Length
    )
    {
        OtherPiece->Length += Piece.Length;
        return;
    }

    usz OffsetPre = OtherPiece->Index;
    usz LenPre = RelativeOffset;
    usz OffsetPost = OffsetPre+LenPre;
    usz LenPost = OtherPiece->Length - LenPre;

    buffer_piece Pieces[3];
    Pieces[0] = *OtherPiece;
    Pieces[0].Index = OffsetPre;
    Pieces[0].Length = LenPre;
    Pieces[1] = Piece;
    Pieces[2] = *OtherPiece;
    Pieces[2].Index = OffsetPost;
    Pieces[2].Length = LenPost;

    PieceTable->Pieces.Remove(TBLIndex.PieceIndex);

    usz Index = 0;
    for (usz I = 0; I < 3; I++)
    {
        if (Pieces[I].Length > 0)
        {
            PieceTable->Pieces.Insert(Pieces[I], TBLIndex.PieceIndex+Index);
            Index++;
        }
    }
}

void _PieceTable_Remove(buffer_piece_table *PieceTable, usz Offset, usz Length)
{
    if (Offset + Length == 0)
    {
        return;
    }

    piece_table_index From = _PieceTable_Index2(PieceTable, Offset);
    piece_table_index To = _PieceTable_Index2(PieceTable, Offset+Length);

    usz EndOffset = Offset+Length;
    
    if (From.PieceIndex == To.PieceIndex)
    {
        buffer_piece *Piece = PieceTable->Pieces.Get(From.PieceIndex);

        usz LenPre = Offset - From.PieceOffset;
        usz LenPost = Piece->Length - LenPre - Length;

        buffer_piece Pieces[2];

        Pieces[0] = *Piece;
        Pieces[0].Length = LenPre;
        Pieces[1] = *Piece;
        Pieces[1].Index = Offset+Length;
        Pieces[1].Length = LenPost;
        PieceTable->Pieces.Remove(From.PieceIndex);

        usz Index = 0;
        if (LenPre > 0)
        {
            PieceTable->Pieces.Insert(Pieces[0], From.PieceIndex+Index);
            Index++;
        }
        if (LenPost > 0)
        {
            PieceTable->Pieces.Insert(Pieces[1], From.PieceIndex+Index);
            Index++;
        }
    }
    else
    {
        buffer_piece PieceFrom = *PieceTable->Pieces.Get(From.PieceIndex);
        buffer_piece PieceTo = *PieceTable->Pieces.Get(To.PieceIndex);

        PieceTable->Pieces.RemoveRange(From.PieceIndex, To.PieceIndex);

        buffer_piece Pieces[2];
        Pieces[0] = PieceFrom;
        Pieces[0].Length = Offset-From.PieceOffset;
        Pieces[1] = PieceTo;
        Pieces[1].Index = Offset+Length;
        Pieces[1].Length = PieceTo.Length-(Offset+Length-To.PieceOffset);

        usz Index = 0;
        if (Pieces[0].Length > 0)
        {
            PieceTable->Pieces.Insert(Pieces[0], From.PieceIndex+Index);
            Index++;
        }
        if (Pieces[1].Length > 0)
        {
            PieceTable->Pieces.Insert(Pieces[1], From.PieceIndex+Index);
            Index++;
        }
    }

    if (PieceTable->Pieces.Count() == 0)
    {
        PieceTable->Pieces.Append({buffer_piece_type::Original, 0, 0});
    }
}


void _PrintEdit(buffer_edit Edit)
{
    printf("DoEdit: %d %zu %zu", (int)Edit.Type, Edit.At.Index, Edit.Length);
    if (Edit.Type == buffer_edit_type::Insert)
    {
        printf(" (%s)\n", Edit.Data.Data);
    }
    else if (Edit.Type == buffer_edit_type::Remove)
    {
        printf(" (remove)\n");
    }
}

buffer buffer::Create()
{
    return buffer::CreateFromStr(""_s);
}

buffer buffer::CreateFromStr(str Str)
{
    buffer Result = {};
    Result.Original = str_builder::Create();
    Result.Add = str_builder::Create();
    Result.PieceTable = _PieceTable_Create();
    Result.Lines = vec<line_segment>::Create();
    Result.Lines.Append({0, Str.Size});
    Result.Original.Append(Str);
    Result.PieceTable.Pieces = vec<buffer_piece>::Create();
    Result.PieceTable.Pieces.Append({buffer_piece_type::Original, 0, Str.Size});
    Result.Size = Str.Size;
    return Result;
}

void buffer::Destroy()
{
    Original.Destroy();
    Add.Destroy();
    _PieceTable_Destroy(&PieceTable);
}

buffer_edit SanitizeEdit(buffer *Buffer, buffer_edit Edit)
{
    if (Edit.Type == buffer_edit_type::Insert)
    {
        Edit.At = Buffer->SanitizeCursor(Edit.At);
    }
    else if (Edit.Type == buffer_edit_type::Remove)
    {
        buffer_cursor At1 = Buffer->SanitizeCursor(Edit.At);
        buffer_cursor At2 = Buffer->SanitizeCursor({ (i64)(Edit.At.Index+Edit.Length) });
        Edit.At = At1;
        Edit.Length = At2.Index-At1.Index;
    }
    return Edit;
}

void UpdateLineLength(buffer *Buffer, usz Line, i32 Delta)
{
    Buffer->Lines.Get(Line)->Size += Delta;

    for (usz I = Line+1; I < Buffer->Lines.Count(); I++)
    {
        Buffer->Lines.Get(I)->Offset += Delta;
    }
}

void InsertLineAt(buffer *Buffer, usz Line)
{
    usz Offset = 0;
    if (Line == 0)
    {
        Offset = 0;
    }
    else
    {
        Offset = Buffer->Lines.Get(Line-1)->Offset+Buffer->Lines.Get(Line-1)->Size;
    }

    Buffer->Lines.Insert({Offset, 0}, Line);
}

void RemoveLine(buffer *Buffer, usz Line)
{
    Buffer->Lines.Remove(Line);
}

i32 GetLineFromOffset(buffer *Buffer, usz Offset)
{
    for (usz I = 0; I < Buffer->Lines.Count(); I++)
    {
        line_segment *Line = Buffer->Lines.Get(I);
        bool IsLastLine = I == Buffer->Lines.Count()-1;

        if (Offset >= Line->Offset && (IsLastLine || Offset < Line->Offset+Line->Size))
        {
            return I;
        }
    }

    assert(false && "GetLineFromOffset: Offset not found");
    return 0;
}

virtual_cursor GetVirtualCursor(buffer *Buffer, usz Offset)
{
    virtual_cursor Result = {};
    Result.Line = GetLineFromOffset(Buffer, Offset);
    Result.Column = Offset - Buffer->Lines.Get(Result.Line)->Offset;
    return Result;
}

void UpdateLines(buffer *Buffer, buffer_edit Edit)
{
    if (Edit.Type == buffer_edit_type::Insert)
    {
        usz Offset = Buffer->SanitizeCursor(Edit.At).Index;
        usz Length = Edit.Length;

        i32 Line = GetLineFromOffset(Buffer, Offset);

        i32 ChunkStart = 0;

        for (usz I = 0; I < Edit.Data.Size; I++)
        {
            // TODO: Update size of the line
            if (Edit.Data.Data[I] == '\n')
            {
                UpdateLineLength(Buffer, Line, I+1-ChunkStart);
                ChunkStart = I+1;
                InsertLineAt(Buffer, Line+1);
                Line++;
                I++;
            }
        }

        UpdateLineLength(Buffer, Line, Edit.Data.Size-ChunkStart);
    }
    else if (Edit.Type == buffer_edit_type::Remove)
    {
        usz Offset = Buffer->SanitizeCursor(Edit.At).Index;
        usz Length = Edit.Length;

        virtual_cursor Start = GetVirtualCursor(Buffer, Offset);
        virtual_cursor End = GetVirtualCursor(Buffer, Offset+Length);

        if (Start.Line == End.Line)
        {
            UpdateLineLength(Buffer, Start.Line, -Length);
        }
        else
        {
            i32 FirstLineSize = Buffer->Lines.Get(Start.Line)->Size;
            i32 LastLineSize = Buffer->Lines.Get(End.Line)->Size;

            UpdateLineLength(Buffer, Start.Line, -(FirstLineSize-Start.Column) + (LastLineSize-End.Column));

            for (usz I = Start.Line+1; I <= End.Line; I++)
            {
                RemoveLine(Buffer, I);
            }
        }
    }
}

buffer_cursor buffer::DoEdit(buffer_edit Edit)
{
    Edit = SanitizeEdit(this, Edit);
    UpdateLines(this, Edit);

    if (Edit.Type == buffer_edit_type::Insert)
    {
        usz StartOffset = Add.Size;

        Add.Append(Edit.Data);

        buffer_piece Piece = { buffer_piece_type::Add, StartOffset, Edit.Length };

        _PieceTable_Insert(&PieceTable, Piece, Edit.At.Index);

        Size += Edit.Length;

        return { (i64)(Edit.At.Index+Edit.Length) };
    }
    else if (Edit.Type == buffer_edit_type::Remove)
    {
        _PieceTable_Remove(&PieceTable, Edit.At.Index, Edit.Length);

        Size -= Edit.Length;

        return { (i64)(Edit.At.Index) };
    }

    return {};
}

buffer_range buffer::SanitizeRange(buffer_range Range)
{
    Range.Start = SanitizeCursor(Range.Start);
    Range.End = SanitizeCursor(Range.End);
    return Range;
}

buffer_cursor buffer::SanitizeCursor(buffer_cursor Cursor)  
{
    if (Cursor.Index < 0)
    {
        Cursor.Index = 0;
    }
    else if ((usz)Cursor.Index > Size)
    {
        Cursor.Index = Size;
    }
    return Cursor;
}

str_builder buffer::ToStrBuilder()
{
    str_builder Result = str_builder::Create();
    for (usz I = 0; I < PieceTable.Pieces.Count(); I++)
    {
        buffer_piece *Piece = PieceTable.Pieces.Get(I);
        if (Piece->Type == buffer_piece_type::Add)
        {
            Result.Append({Add.Data+Piece->Index, Piece->Length});
        }
        else
        {
            Result.Append({Original.Data+Piece->Index, Piece->Length});
        }
    }
    return Result;
}

bool buffer::IsValid()
{
    // TODO: Not a good check, but it's good enough for now
    return this->PieceTable.Pieces.Count() > 0;
}

void PrintBufferPieceTable(buffer *Buffer)
{
    printf("===== BEGIN PIECE TABLE =====\n");
    for (usz I = 0; I < Buffer->PieceTable.Pieces.Count(); I++)
    {
        buffer_piece *Piece = Buffer->PieceTable.Pieces.Get(I);
        printf("Piece %zu: %s Idx:%zu Len:%zu '%.*s'\n", 
            I, 
            Piece->Type == buffer_piece_type::Add ? "Add" : "Original", 
            Piece->Index, 
            Piece->Length, 
            (int)Piece->Length, 
            Piece->Type == buffer_piece_type::Add ? (Buffer->Add.Data+Piece->Index) : (Buffer->Original.Data+Piece->Index)
        );
    }
    printf("===== END PIECE TABLE =====\n");
}

void PrintLineLengths(buffer *Buffer)
{
    for (usz I = 0; I < Buffer->Lines.Count(); I++)
    {
        printf("Line %zu: (ofs:%zu, size:%zu)\n", I, Buffer->Lines.Get(I)->Offset, Buffer->Lines.Get(I)->Size);
    }
}
