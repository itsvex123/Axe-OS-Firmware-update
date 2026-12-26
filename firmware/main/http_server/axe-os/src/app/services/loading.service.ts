import { Injectable } from '@angular/core';
import { BehaviorSubject, Observable, defer, finalize } from 'rxjs';

@Injectable({
  providedIn: 'root'
})
export class LoadingService {

  public loading$: BehaviorSubject<boolean> = new BehaviorSubject(false);

  private active = 0;
  constructor() { }

  public lockUIUntilComplete() {
    return <T>(source: Observable<T>): Observable<T> => {
      return defer(() => {
        this.active++;
        this.loading$.next(true);
        return source.pipe(finalize(() => {
          this.active--;
          this.loading$.next(this.active > 0);
        }));
      });
    };
  }
}
