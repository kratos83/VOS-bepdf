/*  
 * BePDF: The PDF reader for VOS.
 * 	 Copyright (C) 1997 Benoit Triquet.
 * 	 Copyright (C) 1998-2000 Hubert Figuiere.
 * 	 Copyright (C) 2000-2011 Michael Pfeiffer.
 * 	 Copyright (C) 2013 waddlesplash.
 *
 * This program is free software; you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation; either version 2 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program; if not, write to the Free Software
 * Foundation, Inc., 675 Mass Ave, Cambridge, MA 02139, USA.
 */

// BeOS
#include <Bitmap.h>
#include <Message.h>
#include <PrintJob.h>
#include <View.h>
// xpdf
#include <Object.h>
#include <Gfx.h>
// BePDF
#include "BepdfApplication.h"
#include "PDFView.h"
#include "PrintingProgressWindow.h"
#include "BePDF.h"
#include "AnnotationRenderer.h"

///////////////////////////////////////////////////////////////////////////
/*
	based up Be sample code in "Be Newsletter Volume 2, Issue 18 -- May 6, 1998"
*/

// The page setup of V\OS shows a page in its preview when the settings carry
// it as archived bitmaps: upright, and turned a quarter for a sheet of the
// other orientation.
static const char* kPreviewPage = "preview_page";
static const char* kPreviewPageRotated = "preview_page_rotated";
static const float kPreviewSide = 360.0f;


// A copy of the page that is at most kPreviewSide on its long side.
static BBitmap*
ScaledPage(const BBitmap* source)
{
	BRect bounds = source->Bounds();
	float width = bounds.Width() + 1;
	float height = bounds.Height() + 1;
	float scale = kPreviewSide / (width > height ? width : height);
	if (scale > 1.0f)
		scale = 1.0f;

	int32 scaledWidth = (int32)(width * scale);
	int32 scaledHeight = (int32)(height * scale);
	if (scaledWidth < 1)
		scaledWidth = 1;
	if (scaledHeight < 1)
		scaledHeight = 1;

	BBitmap* page = new BBitmap(BRect(0, 0, scaledWidth - 1, scaledHeight - 1),
		B_RGB32, true);
	if (page->InitCheck() != B_OK || !page->IsValid()) {
		delete page;
		return NULL;
	}

	BView* view = new BView(page->Bounds(), "scale", B_FOLLOW_NONE, 0);
	page->AddChild(view);
	if (page->Lock()) {
		view->SetHighColor(255, 255, 255);
		view->FillRect(view->Bounds());
		view->DrawBitmap(source, bounds, view->Bounds(),
			B_FILTER_BITMAP_BILINEAR);
		view->Sync();
		page->Unlock();
	}
	page->RemoveChild(view);
	delete view;
	return page;
}


// The page turned a quarter clockwise.
static BBitmap*
TurnedPage(const BBitmap* page)
{
	int32 width = (int32)page->Bounds().Width() + 1;
	int32 height = (int32)page->Bounds().Height() + 1;

	BBitmap* turned = new BBitmap(BRect(0, 0, height - 1, width - 1), B_RGB32);
	if (turned->InitCheck() != B_OK) {
		delete turned;
		return NULL;
	}

	const uint8* from = (const uint8*)page->Bits();
	uint8* to = (uint8*)turned->Bits();
	for (int32 y = 0; y < height; y++) {
		const uint32* row = (const uint32*)(from + y * page->BytesPerRow());
		for (int32 x = 0; x < width; x++) {
			// The pixel at (x, y) goes to (height - 1 - y, x).
			uint32* target = (uint32*)(to
				+ x * turned->BytesPerRow()) + (height - 1 - y);
			*target = row[x];
		}
	}
	return turned;
}


// Puts the page in the settings, upright and turned.
static void
AddPagePreview(BMessage* settings, const BBitmap* source)
{
	settings->RemoveName(kPreviewPage);
	settings->RemoveName(kPreviewPageRotated);
	if (source == NULL || !source->IsValid())
		return;

	BBitmap* page = ScaledPage(source);
	if (page == NULL)
		return;
	BBitmap* turned = TurnedPage(page);

	BMessage archive;
	if (page->Archive(&archive) == B_OK)
		settings->AddMessage(kPreviewPage, &archive);
	if (turned != NULL) {
		BMessage turnedArchive;
		if (turned->Archive(&turnedArchive) == B_OK)
			settings->AddMessage(kPreviewPageRotated, &turnedArchive);
	}
	delete turned;
	delete page;
}


status_t
PDFView::PageSetup()
{
	status_t result = B_ERROR;

	BPrintJob  printJob(this->mTitle->String());

	// Tell the page setup what the document looks like, so it can start in
	// the right orientation and show the page in its preview.
	BMessage settings;
	if (mPrintSettings != NULL) {
		/* page setup has already been run */
		settings = *mPrintSettings;
	}
	if (mDoc != NULL && mCurrentPage >= 1
		&& mCurrentPage <= mDoc->getNumPages()) {
		float width = mDoc->getPageCropWidth(mCurrentPage);
		float height = mDoc->getPageCropHeight(mCurrentPage);
		if (mDoc->getPageRotate(mCurrentPage) == 90
			|| mDoc->getPageRotate(mCurrentPage) == 270) {
			float swap = width; width = height; height = swap;
		}
		if (mRotation == 90 || mRotation == 270) {
			float swap = width; width = height; height = swap;
		}
		// 0 is portrait, 1 landscape; what was chosen before is kept.
		int32 orientation;
		if (settings.FindInt32("orientation", &orientation) != B_OK)
			settings.AddInt32("orientation", width > height ? 1 : 0);
	}
	AddPagePreview(&settings, mBitmap);
	printJob.SetSettings(new BMessage(settings));

	result = printJob.ConfigPage();

	if (result == B_NO_ERROR) {
	
		delete mPrintSettings;
		mPrintSettings = printJob.Settings();
		// The pictures were only for the dialog, they do not belong in the
		// settings that are kept and used for printing.
		if (mPrintSettings != NULL) {
			mPrintSettings->RemoveName(kPreviewPage);
			mPrintSettings->RemoveName(kPreviewPageRotated);
		}
	}

	return result;
}


///////////////////////////////////////////////////////////////////////////
class PrintView : public BView {
public:
	PrintView(PDFView *view, PDFDoc *mDoc, PageRenderer* pageRenderer, BMessage *printSettings, const char *title, BRect rect);

	void SetPage(int32 page);
	void Draw(BRect updateRect);
	friend int32 printing_thread(void *data);
	
	void Print();

private:
	static void RedrawCallback(void *data, int left, int top, int right, int bottom, bool composited);
	void Redraw(int left, int top, int right, int bottom, bool composited);
	static GBool AbortCheckCallback(void *data);

	PDFView *mView;
	PDFDoc *mDoc;
	bool mColorMode;
	PageRenderer *mPageRenderer;
	BeSplashOutputDev *mOutputDev;
	int mPageWidth; // of print page
	int mPageHeight; // of print page
	int mSliceY;
	int mSliceHeight;
	int32 mCurrentPage;
	char *mTitle;
	int mZoom;
	double mScale;
	int mRotation;
	int16 mPrintSelection;
	int16 mPrintOrder;
	BMessage *mPrintSettings;
	BRect mRect;
	PrintingProgressWindow *mProgressWindow;
};

///////////////////////////////////////////////////////////////////////////
PrintView::PrintView(PDFView *view, PDFDoc *doc, PageRenderer* pageRenderer, BMessage *printSettings, const char *title, BRect rect) :
	BView (BRect(1000, 1000, 1000+rect.Width(), 1000+rect.Height()), "print_view", B_FOLLOW_NONE, B_WILL_DRAW) {
	GlobalSettings *s = gApp->GetSettings();
	mView = view; // PDFView
	mDoc = doc; 
	mPageRenderer = pageRenderer;
	mPrintSettings = printSettings;
	mTitle = (char*)title;
	mZoom = s->GetZoomPrinter(); 
	mRotation = (int)s->GetRotationPrinter();
	mRect = rect;
	mScale = s->GetDPI() / 72.0;
	mPrintSelection = s->GetPrintSelection();
	mPrintOrder = s->GetPrintOrder();

	SplashColor backgroundColor;
	backgroundColor[0] = 255;
	backgroundColor[1] = 255;
	backgroundColor[2] = 255;
	
	BeSplashOutputDev::ColorMode colorMode;
	mColorMode = s->GetPrintColorMode() == GlobalSettings::PRINT_COLOR_MODE;
	if (mColorMode) {
		colorMode = BeSplashOutputDev::kColorMode;
	} else {
		colorMode = BeSplashOutputDev::kGrayScaleMode;
	}
	
	mOutputDev = new BeSplashOutputDev(gFalse, backgroundColor, gFalse, RedrawCallback, this, colorMode);
	
	mOutputDev->startDoc(NULL);
	mOutputDev->startDoc(doc->getXRef());
}


///////////////////////////////////////////////////////////////////////////
GBool PrintView::AbortCheckCallback(void *data) {
	PrintView *printView = static_cast<PrintView*>(data);
	PrintingProgressWindow *progress = printView->mProgressWindow;
	return progress->Stopped() || progress->Aborted();
}

///////////////////////////////////////////////////////////////////////////
void PrintView::RedrawCallback(void *data, int left, int top, int right, int bottom, bool composited) {
	PrintView *printView = (PrintView*)data;
	printView->Redraw(left, top, right, bottom, composited);
}

#define SLICE 1

void PrintView::Redraw(int left, int top, int right, int bottom, bool composited) {
#if SLICE
	mOutputDev->redraw(0, 0, this, 0, mSliceY, mPageWidth, mSliceHeight, composited);
#else
	mOutputDev->redraw(0, 0, this, 0, 0, mPageWidth, mPageHeight, composited);
#endif
}

///////////////////////////////////////////////////////////////////////////
void PrintView::SetPage(int32 page) {
	mCurrentPage = page;
}

///////////////////////////////////////////////////////////////////////////
void
PrintView::Draw(BRect updateRect)
{
	if (Window()->Lock()) {
		// PDFLock lock;
		int32 zoomDPI = mZoom * 72 / 100;
		double dpi = mScale * zoomDPI;
#if SLICE
		// About 4 MB per slice (color mode requires 4 bytes per pixel;
		// monochrome mode requires 1 bytes per pixel).
		// Note because xpdf rasterizes into a bitmap and when the
		// rendered slice is drawn into the view, this it is converted to a
		// BBitmap actually twice as much memory is allocated temporary.
		const int64 maxSize = 
			mColorMode ? 
				1024 * 1024 : 
				4 * 1024 * 1024;
		int64 slices = mPageWidth * (int64)mPageHeight / maxSize;
		if (slices <= 0) {
			slices = 1;
		}		
		mSliceHeight = mPageHeight / slices;
		if (mSliceHeight <= 0) {
			mSliceHeight = 1;
		}
		for (mSliceY = 0; mSliceY < mPageHeight; mSliceY += mSliceHeight) {
			if (mSliceY + mSliceHeight > mPageHeight) {
				mSliceHeight = mPageHeight - mSliceY;
			}
		
			// fprintf(stderr, "sliceY %d sliceHeight %d\n",
			//	mSliceY, mSliceHeight);
			
			if (mSliceHeight <= 0) {
				break;
			}
		
			mDoc->displayPageSlice (mOutputDev, mCurrentPage, 
				dpi, dpi, // h/v DPI
				mRotation, 
				gFalse, // use media box
				gFalse, // crop
				gTrue, // printing
				0, // slice X
				mSliceY,
				mPageWidth, // slice width
				mSliceHeight,
				AbortCheckCallback, this);
			
		}
#else
		mDoc->displayPage (mOutputDev, mCurrentPage, 
			dpi, dpi, // h/v DPI
			mRotation, 
			gFalse, // use media box
			gFalse, // crop
			gTrue, // printing
			AbortCheckCallback, this);
#endif		
		
		Annotations* annots = mPageRenderer->GetAnnotationsForPage(mCurrentPage);
		{ // Don't remove this block; ar-dtor must be called after Iterate()!
			AnnotationRenderer ar(this, mOutputDev->getDefCTM(), mScale * zoomDPI, false);
			annots->Iterate(&ar);
		}
		Flush();
		Window()->Unlock();
	}
}


// printing thread
int32 printing_thread(void *data) {
	PrintView *view = (PrintView*)data;
	view->Print();
	delete view;
	return 0;
}


void PrintView::Print() {
	BPrintJob printJob(mTitle);
	printJob.SetSettings(new BMessage(*mPrintSettings));
	PrintingProgressWindow *progress = NULL;
	PrintingHiddenWindow *hiddenWin = NULL;
	
	if (printJob.ConfigJob() == B_OK) {
		int32  curPage = 1;
		int32  firstPage;
		int32  lastPage;
		int32  pagesInDocument;
		BRect  pageRect = printJob.PrintableRect();

		pagesInDocument = mDoc->getNumPages ();
		firstPage = printJob.FirstPage();
		lastPage = printJob.LastPage();
		if (firstPage < 1) {
			firstPage = 1;
		}
		if (lastPage > pagesInDocument) {
			lastPage = pagesInDocument;
		}
		
		if (mScale == 0) { // set DPI to maximum of printer resolution
		int32 xdpi, ydpi;
			printJob.GetResolution(&xdpi, &ydpi);
			// Max. 300 DPI otherwise we might run out of memory
			// and freeze BeOS!
			// TODO Change if/when Zeta/Haiku can handle more memory!
			if (xdpi > 300) {
				xdpi = 300;
			}
			if (ydpi > 300) {
				ydpi = 300;
			}
#ifdef MORE_DEBUG
			fprintf(stderr, "print resolution= %d %d\n", xdpi, ydpi);
#endif
			if (xdpi > 0 && ydpi > 0) {
				if (xdpi > ydpi) {
					mScale = xdpi / 72;
				} else {
					mScale = ydpi / 72;
				}
			} else {
				mScale = 300 / 72; // default
			}
		}
		
		bool normalOrder = mPrintOrder == GlobalSettings::NORMAL_PRINT_ORDER;
		int16 incr = (mPrintSelection == GlobalSettings::PRINT_ALL_PAGES) ? 1 : 2;
		int32 pages = 0;

		switch (mPrintSelection) {
			case GlobalSettings::PRINT_ALL_PAGES:
				pages = lastPage - firstPage + 1;
				break;
			case GlobalSettings::PRINT_EVEN_PAGES:
				if (firstPage % 2 == 1) firstPage ++;
				if (lastPage % 2 == 1) lastPage --;
				pages = (lastPage - firstPage) / 2 + 1;
				break;
			case GlobalSettings::PRINT_ODD_PAGES:
				if (firstPage % 2 == 0) firstPage ++;
				if (lastPage % 2 == 0) lastPage --;
				pages = (lastPage - firstPage) / 2 + 1;
				break;
		}

		if (normalOrder) {
			curPage = firstPage;
		} else {
			curPage = lastPage;
			incr = -incr;
		}
		
		hiddenWin = new PrintingHiddenWindow(BRect(-100, -100, -10, -10));
		mProgressWindow = progress = new PrintingProgressWindow(mTitle, mRect, pages);
		if (hiddenWin->Lock()) {
			hiddenWin->AddChild(this);
			SetScale(1.0 / mScale);
			hiddenWin->Unlock();
		}

		int32 zoomDPI = mZoom * 72 / 100;
		zoomDPI = (int32) (zoomDPI * mScale);

		printJob.BeginJob();	

		for (; ((normalOrder && (curPage <= lastPage)) || (!normalOrder && (curPage >= firstPage))) && !progress->Stopped(); curPage += incr) {
			SetPage(curPage);
			progress->SetPage(curPage);
			float width = RealSize (mDoc->getPageCropWidth (curPage), zoomDPI);
			float height = RealSize (mDoc->getPageCropHeight (curPage), zoomDPI);

			if ((mDoc->getPageRotate(curPage) == 90) ||
				(mDoc->getPageRotate(curPage) == 270)) {
				float h = width; width = height; height = h;
			}

			if ((mRotation == 90) || (mRotation == 270)) {
				float h = width; width = height; height = h;
			}
			
			mPageWidth = (int)width;
			mPageHeight = (int)height;
			BRect curPageRect(0, 0, width, height);
			// center page
			BPoint origin((pageRect.Width() - width / mScale) / 2,
							(pageRect.Height() - height / mScale) / 2);

			printJob.DrawView(this, curPageRect, origin);
			
			printJob.SpoolPage();
			if (!printJob.CanContinue() || progress->Aborted()) {

				if (hiddenWin->Lock()) {
					hiddenWin->RemoveChild(this);
					hiddenWin->Unlock();
				}
				goto catastrophic_exit;
			}
		}
		if (hiddenWin->Lock()) {
			hiddenWin->RemoveChild(this);
			hiddenWin->Unlock();
		}

		printJob.CommitJob();
	}

catastrophic_exit:
	if (progress != NULL) progress->PostMessage(B_QUIT_REQUESTED);
	if (hiddenWin != NULL) hiddenWin->PostMessage(B_QUIT_REQUESTED);
	delete mOutputDev;
	
	// restore the page 
	BWindow *w = mView->Window();
	if (w->Lock()) {
		mView->RestartDoc();
		w->Unlock();
	}
}

///////////////////////////////////////////////////////////////////////////
void 
PDFView::Print()
{
	if (mPrintSettings == NULL && PageSetup() != B_NO_ERROR) {
		return;
	}
	
	PrintView *pView = new PrintView(this, mDoc, &mPageRenderer, mPrintSettings, 
		mTitle->String(), 
		Bounds());

	thread_id tid = spawn_thread(printing_thread, "printing_thread", B_NORMAL_PRIORITY, pView);
	resume_thread(tid);
}

